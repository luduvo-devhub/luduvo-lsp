#include "Platform/luduvo/LuduvoPlatform.hpp"

#include "LSP/DocumentationParser.hpp"
#include "LSP/LuauExt.hpp"
#include "LSP/Workspace.hpp"
#include "Platform/luduvo/hover/LuduvoHoverAnalysis.hpp"
#include "Platform/luduvo/hover/LuduvoHoverRenderer.hpp"
#include "Platform/luduvo/LuduvoSymbols.hpp"

#include "Luau/ToString.h"

using namespace luduvo::hover;

static std::string documentationDebug(const WorkspaceFolder* workspace, const std::optional<Luau::DocumentationSymbol>& symbol)
{
    if (!workspace || !symbol || !workspace->client->getConfiguration(workspace->rootUri).reporting.uiEnabled("documentation.sources"))
        return {};
    const auto metadata = workspace->documentationMetadataForSymbol(*symbol);
    if (!metadata || metadata->documentationSources.empty())
        return {};

    constexpr std::pair<std::string_view, std::string_view> fields[] = {
        {"documentation", "Summary"}, {"code_sample", "Example"}, {"default", "Default"}, {"notes", "Notes"},
        {"deprecated", "Deprecation status"}, {"deprecation", "Replacement guidance"},
    };
    static const std::map<std::string, std::string_view> names = {
        {"declaration", "Declaration file"}, {"website", "Luduvo website"}, {"studio", "Studio embedded docs"},
        {"mcp", "Studio MCP docs archive"}, {"override", "LSP documentation override"},
    };
    std::string sections;
    for (const auto& [field, label] : fields)
    {
        const auto source = metadata->documentationSources.find(std::string(field));
        if (source == metadata->documentationSources.end())
            continue;
        if (const auto name = names.find(source->second); name != names.end())
            sections += "- " + std::string(label) + " · " + std::string(name->second) + "\n";
    }
    return sections.empty() ? "" : "\n\n**Documentation sources**\n\n" + sections;
}

std::optional<lsp::Hover> LuduvoPlatform::handleTypeHover(const PlatformHoverContext& context)
{
    if (configuration.context.lazyRefresh && fileResolver)
        notifyContextState(fileResolver->getUri(context.moduleName), false);
    const auto& subject = context.subject;
    if (subject.literal)
        return std::nullopt;
    const auto platform = workspaceFolder ? workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).platform
                                          : ClientPlatformConfiguration{};
    const bool rich = configuration.hover.presentation == LuduvoHoverPresentation::Rich && platform.featureEnabled("hover.platform.rich");
    if (!rich && !platform.featureEnabled("hover.standard"))
        return std::nullopt;
    if (configuration.hover.sections.empty())
        return lsp::Hover{{lsp::MarkupKind::Markdown, ""}};
    const auto provenance = documentationDebug(workspaceFolder, subject.documentationSymbol);
    const auto stale = schemas ? schemas->staleHint(context.moduleName, subject.node->asExpr(), subject.type) : "";
    if (!rich)
    {
        const auto debug = provenance + stale + (schemas ? schemas->debug(context.moduleName, subject.node->asExpr(), subject.type) : "");
        if (debug.empty() || !workspaceFolder)
            return std::nullopt;
        return lsp::Hover{{lsp::MarkupKind::Markdown, renderStandardHover(subject, workspaceFolder->getModule(context.moduleName),
                                                          workspaceFolder->client->getConfiguration(workspaceFolder->rootUri).hover) +
                                                          debug}};
    }

    Luau::ToStringOptions options;
    options.exhaustive = true;
    options.useLineBreaks = true;
    options.functionTypeArguments = true;
    options.hideNamedFunctionTypeParameters = false;
    options.hideTableKind = !context.showTableKinds;
    options.scope = subject.scope;
    options.maxTableLength = 0;
    // Limit Luau's expansion before allocating the hover preview.
    options.maxTypeLength = 8192;

    const auto hoverType = subject.callSignature.value_or(subject.type);
    const std::string rawType = Luau::toString(hoverType, options);
    const auto& declarationTarget = subject.declaration;
    const bool directMemberInitializer = subject.directMemberInitializer;

    const auto& documentationSymbol = subject.documentationSymbol;
    std::optional<PrintedDocumentation> documentation;
    if (subject.documentation)
        documentation = *subject.documentation;

    const Luau::TypeId resolvedType = Luau::follow(hoverType);
    std::optional<std::string> fallbackTitle = types::getTypeName(resolvedType);
    if (!fallbackTitle && Luau::is<Luau::PrimitiveType, Luau::SingletonType, Luau::UnionType, Luau::IntersectionType>(resolvedType))
        fallbackTitle = rawType;
    if (!fallbackTitle && !declarationTarget.name.empty())
        fallbackTitle = declarationTarget.name;

    auto renderedType = normalizeRichHoverType(hoverType, options);
    const auto limit = configuration.hover.maxTypeDefinitionLength;
    if (declarationTarget.kind == HoverDeclarationKind::Global && limit && renderedType.size() > *limit &&
        renderedType.find(" where ") != std::string::npos)
    {
        auto compact = options;
        compact.exhaustive = false;
        compact.hideTableAliasExpansions = true;
        renderedType = normalizeRichHoverType(hoverType, compact);
    }
    const std::string expandedType = Luau::is<Luau::ExternType, Luau::UnionType>(resolvedType)
                                         ? getRichHoverTypeDefinition(hoverType, options)
                                         : renderedType;
    const std::string declaration = makeDeclaration(hoverType, renderedType, expandedType, declarationTarget, options);
    std::optional<Luau::Property> property;
    if (subject.property)
        property = *subject.property;
    const auto constrainedResources = resolveResourceBindings(documentationSymbol, subject.type);
    RichHoverInput hoverInput{
        hoverType, declaration, documentationSymbol, std::move(property), documentation, fallbackTitle, directMemberInitializer, true};
    hoverInput.overloads = makeRichHoverOverloads(hoverType, declarationTarget, options, constrainedResources);
    std::string rendered = renderRichHover(configuration.hover, analyzeRichHover(constrainedResources, hoverInput)) + provenance;
    if (schemas)
        rendered += stale + schemas->debug(context.moduleName, subject.node->asExpr(), subject.type);
    return lsp::Hover{{lsp::MarkupKind::Markdown, std::move(rendered)}};
}

std::optional<lsp::MarkupContent> LuduvoPlatform::handleCompletionDocumentation(const PlatformCompletionDocumentationContext& context)
{
    if (!context.entry.type || !workspaceFolder)
        return std::nullopt;
    if (configuration.hover.sections.empty())
        return lsp::MarkupContent{lsp::MarkupKind::Markdown, ""};

    auto documentationSymbol =
        resolveDocumentationSymbol(*context.entry.type, context.entry.documentationSymbol, getEnvironmentForModule(context.moduleName));
    std::optional<PrintedDocumentation> documentation;
    if (documentationSymbol)
        documentation =
            workspaceFolder->documentationForSymbol(*documentationSymbol);
    if (configuration.hover.presentation != LuduvoHoverPresentation::Rich)
    {
        const auto debug = documentationDebug(workspaceFolder, documentationSymbol) +
                           (schemas ? schemas->debug(context.moduleName, nullptr, *context.entry.type) : "");
        if (documentation && documentation->deprecated)
            return lsp::MarkupContent{lsp::MarkupKind::Markdown, renderDocumentation(*documentation) + debug};
        if (debug.empty())
            return std::nullopt;
        return lsp::MarkupContent{lsp::MarkupKind::Markdown, context.fallbackDocumentation.value_or("") + debug};
    }

    if (!documentation && context.fallbackDocumentation && !context.fallbackDocumentation->empty())
        documentation = PrintedDocumentation{*context.fallbackDocumentation, std::nullopt};

    std::optional<Luau::Property> property;
    if (context.entry.prop)
        property = **context.entry.prop;
    const auto constrainedResources = resolveResourceBindings(documentationSymbol, *context.entry.type);
    std::string rendered = renderRichHover(configuration.hover,
        analyzeRichHover(constrainedResources, RichHoverInput{*context.entry.type, Luau::toString(Luau::follow(*context.entry.type)),
                                                   documentationSymbol, std::move(property), documentation, context.name, false, false}));
    rendered += documentationDebug(workspaceFolder, documentationSymbol);
    if (schemas)
        rendered += schemas->debug(context.moduleName, nullptr, *context.entry.type);
    return lsp::MarkupContent{lsp::MarkupKind::Markdown, std::move(rendered)};
}

bool LuduvoPlatform::isCompletionDeprecated(const Luau::ModuleName& moduleName, const Luau::AutocompleteEntry& entry) const
{
    if (!workspaceFolder)
        return false;
    const auto symbol = entry.type ? resolveDocumentationSymbol(*entry.type, entry.documentationSymbol, getEnvironmentForModule(moduleName))
                                   : entry.documentationSymbol;
    if (!symbol)
        return false;
    const auto* metadata = workspaceFolder->documentationMetadataForSymbol(*symbol);
    return metadata && metadata->deprecated;
}

std::optional<lsp::MarkupContent> LuduvoPlatform::handleSignatureHelpDocumentation(const PlatformSignatureHelpDocumentationContext& context)
{
    if (configuration.hover.presentation != LuduvoHoverPresentation::Rich || !workspaceFolder)
        return std::nullopt;

    auto documentationSymbol = resolveDocumentationSymbol(context.type, context.documentationSymbol, getEnvironmentForModule(context.moduleName));
    if (!getLuduvoSymbolIdentity(documentationSymbol))
        return std::nullopt;

    std::optional<PrintedDocumentation> documentation;
    if (documentationSymbol)
        documentation =
            workspaceFolder->documentationForSymbol(*documentationSymbol);
    if (!documentation && !context.fallbackDocumentation.empty())
        documentation = PrintedDocumentation{context.fallbackDocumentation, std::nullopt};

    const auto constrainedResources = resolveResourceBindings(documentationSymbol, context.type);
    return lsp::MarkupContent{lsp::MarkupKind::Markdown,
        renderRichHover(configuration.hover,
            analyzeRichHover(constrainedResources, RichHoverInput{context.type, Luau::toString(Luau::follow(context.type)), documentationSymbol,
                                                       std::nullopt, documentation, std::nullopt, false, false}))};
}

void LuduvoPlatform::handleSignatureHelp(const PlatformSignatureHelpContext& context)
{
    if (configuration.hover.presentation != LuduvoHoverPresentation::Rich)
        return;

    auto documentationSymbol = resolveDocumentationSymbol(context.type, context.documentationSymbol, getEnvironmentForModule(context.moduleName));
    if (!getLuduvoSymbolIdentity(documentationSymbol))
        return;

    for (lsp::SignatureInformation& signature : context.signatureHelp.signatures)
    {
        const size_t activeParameter = signature.activeParameter.value_or(context.signatureHelp.activeParameter);
        std::optional<std::string> activeParameterDocumentation;

        if (signature.parameters)
        {
            if (activeParameter < signature.parameters->size())
            {
                const auto& documentation = signature.parameters->at(activeParameter).documentation;
                if (documentation && !documentation->value.empty())
                    activeParameterDocumentation = documentation->value;
            }

            for (lsp::ParameterInformation& parameter : *signature.parameters)
                parameter.documentation = std::nullopt;
        }

        if (!activeParameterDocumentation)
            continue;

        if (!signature.documentation)
            signature.documentation = lsp::MarkupContent{lsp::MarkupKind::Markdown, ""};
        if (!signature.documentation->value.empty())
            signature.documentation->value += "\n\n";
        signature.documentation->value += "**Active parameter**\n\n" + *activeParameterDocumentation;
    }
}
