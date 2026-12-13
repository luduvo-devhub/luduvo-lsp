#include "Platform/luduvo/LuduvoPlatform.hpp"
#include "Platform/luduvo/LuduvoLifecycle.hpp"
#include "Platform/luduvo/LuduvoSymbols.hpp"
#include "Platform/luduvo/LuduvoTargetResolver.hpp"
#include "Platform/luduvo/hover/LuduvoHoverRenderer.hpp"

#include "LSP/LuauExt.hpp"
#include "LSP/TextDocument.hpp"
#include "LSP/Workspace.hpp"
#include "Luau/StringUtils.h"
#include "Luau/Type.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace
{
Luau::AstExprCall* callFromAncestry(const std::vector<Luau::AstNode*>& ancestry)
{
    for (auto it = ancestry.rbegin(); it != ancestry.rend(); ++it)
        if (auto call = (*it)->as<Luau::AstExprCall>())
            return call;
    return nullptr;
}

bool isLifecycleCompletionPosition(
    const TextDocument& textDocument, const Luau::SourceModule& sourceModule, const std::vector<Luau::AstNode*>& ancestry, Luau::Position position)
{
    for (Luau::AstNode* ancestor : ancestry)
    {
        if (const auto block = ancestor->as<Luau::AstStatBlock>(); block && block != sourceModule.root)
            return false;

        if (ancestor->as<Luau::AstExprFunction>())
            return false;

        if (Luau::AstExpr* expression = ancestor->asExpr();
            expression && !expression->is<Luau::AstExprGlobal>() && !expression->is<Luau::AstExprError>())
            return false;
    }

    const std::string line = textDocument.getLine(position.line);
    if (position.column > line.size())
        return false;

    const std::string_view prefix(line.data(), position.column);
    const auto firstNonWhitespace = std::find_if_not(prefix.begin(), prefix.end(),
        [](unsigned char character)
        {
            return std::isspace(character);
        });
    if (firstNonWhitespace == prefix.end())
        return true;

    if (!std::isalpha(static_cast<unsigned char>(*firstNonWhitespace)) && *firstNonWhitespace != '_')
        return false;

    return std::all_of(firstNonWhitespace + 1, prefix.end(),
        [](unsigned char character)
        {
            return std::isalnum(character) || character == '_';
        });
}

bool hasTopLevelBinding(const Luau::SourceModule& sourceModule, std::string_view name)
{
    for (Luau::AstStat* statement : sourceModule.root->body)
    {
        if (const auto function = statement->as<Luau::AstStatFunction>())
        {
            if (const auto global = function->name->as<Luau::AstExprGlobal>(); global && global->name.value == name)
                return true;
        }
        else if (const auto function = statement->as<Luau::AstStatLocalFunction>())
        {
            if (function->name->name.value == name)
                return true;
        }
        else if (const auto local = statement->as<Luau::AstStatLocal>())
        {
            if (std::any_of(local->vars.begin(), local->vars.end(),
                    [name](const Luau::AstLocal* variable)
                    {
                        return variable->name.value == name;
                    }))
                return true;
        }
        else if (const auto assignment = statement->as<Luau::AstStatAssign>())
        {
            if (std::any_of(assignment->vars.begin(), assignment->vars.end(),
                    [name](const Luau::AstExpr* variable)
                    {
                        const auto global = variable->as<Luau::AstExprGlobal>();
                        return global && global->name.value == name;
                    }))
                return true;
        }
    }
    return false;
}

bool supportsSnippets(const WorkspaceFolder* workspaceFolder)
{
    if (!workspaceFolder || !workspaceFolder->client)
        return false;

    const lsp::ClientCapabilities& capabilities = workspaceFolder->client->capabilities;
    return capabilities.textDocument && capabilities.textDocument->completion && capabilities.textDocument->completion->completionItem &&
           capabilities.textDocument->completion->completionItem->snippetSupport;
}

} // namespace

void LuduvoPlatform::handleCompletion(const TextDocument& textDocument, const Luau::SourceModule& sourceModule, const Luau::ModulePtr& typedModule,
    const std::vector<Luau::AstNode*>& ancestry, Luau::Position position, std::vector<lsp::CompletionItem>& items)
{
    if (configuration.context.lazyRefresh)
        notifyContextState(textDocument.uri(), false);
    const auto config = workspaceFolder->client->getConfiguration(workspaceFolder->rootUri);
    if (config.platform.featureEnabled("completion.platform.lifecycle") && isLifecycleCompletionPosition(textDocument, sourceModule, ancestry, position))
    {
        const bool snippets = supportsSnippets(workspaceFolder);
        for (const LuduvoLifecycleFunction& lifecycle : luduvoLifecycleFunctions)
        {
            if (hasTopLevelBinding(sourceModule, lifecycle.name))
                continue;

            lsp::CompletionItem item;
            item.label = std::string(lifecycle.name);
            item.kind = lsp::CompletionItemKind::Snippet;
            item.detail = "Luduvo lifecycle function";
            item.filterText = std::string(lifecycle.name);
            item.insertText =
                "function " + std::string(lifecycle.name) + "(" + std::string(lifecycle.parameters) + ")\n\t" + (snippets ? "$0" : "") + "\nend";
            item.insertTextFormat = snippets ? lsp::InsertTextFormat::Snippet : lsp::InsertTextFormat::PlainText;
            items.push_back(std::move(item));
        }
    }

    if (schemas && config.platform.featureEnabled("completion.platform.projectContext"))
        schemas->complete(textDocument, sourceModule, position, ancestry, items);

    if (!configuration.resources.completion.enabled || !typedModule || !config.platform.featureEnabled("completion.platform.resources"))
        return;

    Luau::AstExprCall* call = callFromAncestry(ancestry);
    if (!call)
        return;

    Luau::TypeId* callable = typedModule->astTypes.find(call->func);
    if (!callable)
        return;

    Luau::TypeId callableType = Luau::follow(*callable);
    const std::optional<std::string> documentationSymbol =
        luduvo::resolveCallableDocumentationSymbol(sourceModule, *typedModule, *call, callableType);
    const std::optional<std::string> canonicalSymbol = canonicalLuduvoSymbol(documentationSymbol);
    const auto directPath = luduvo::expressionPath(call->func);
    const auto& disabledApis = configuration.resources.completion.disabledApis;
    if (!canonicalSymbol || contains(disabledApis, *canonicalSymbol) || (directPath && contains(disabledApis, *directPath)))
        return;

    const size_t argumentIndex = luduvo::activeArgument(*call, position);
    const bool implicitSelf = call->self || findCallMetamethod(callableType).has_value();
    const size_t typeParameterIndex = argumentIndex + (implicitSelf ? 1 : 0);

    std::optional<LuduvoResolvedResourceBinding> activeBinding;
    for (const LuduvoResolvedResourceBinding& binding : resolveResourceBindings(documentationSymbol, callableType))
    {
        const bool matches = binding.variadic ? typeParameterIndex >= binding.typeParameterIndex : typeParameterIndex == binding.typeParameterIndex;
        if (matches)
        {
            activeBinding = binding;
            break;
        }
    }
    if (!activeBinding || contains(configuration.resources.completion.disabledKinds, activeBinding->kind) ||
        !config.platform.featureEnabled("completion.platform.resources." + activeBinding->kind))
        return;

    const auto replacementRange = luduvo::resourceCompletionRange(textDocument, *call, argumentIndex, position);
    if (!replacementRange)
        return;
    const std::string filterPrefix = luduvo::resourceCompletionFilterPrefix(textDocument, *replacementRange);

    std::unordered_set<std::string> existingLabels;
    existingLabels.reserve(items.size());
    for (const lsp::CompletionItem& item : items)
        existingLabels.insert(item.label);

    const LuduvoResourceGroup* resourceGroup = resourceCatalog.group(activeBinding->kind);
    if (!resourceGroup)
        return;

    const bool showDeprecated = workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).completion.showDeprecatedItems;
    for (const LuduvoResourceName& resource : resourceGroup->resources)
    {
        const std::string& name = resource.name;
        if (name.empty() || (resource.deprecated && !showDeprecated) || !existingLabels.insert(name).second)
            continue;

        lsp::CompletionItem item;
        item.label = name;
        item.kind = lsp::CompletionItemKind::Constant;
        item.detail = resource.builtIn ? "Luduvo " + resourceGroup->kind + " (built-in)" : resourceGroup->kind;
        luduvo::hover::applyResourceCompletionDocumentation(configuration.hover, item, resourceGroup->kind, resource);
        item.filterText = filterPrefix + name;
        item.textEdit = lsp::TextEdit{*replacementRange, "\"" + Luau::escape(name) + "\""};
        items.push_back(std::move(item));
    }
}
