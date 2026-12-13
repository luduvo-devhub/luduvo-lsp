#include "LSP/DocumentationParser.hpp"
#include "LSP/Workspace.hpp"
#include "LSP/LuauExt.hpp"
#include "LuauFileUtils.hpp"
#include <algorithm>

static void parseOptionalString(const json& source, const char* key, std::string& destination)
{
    if (auto value = source.find(key); value != source.end() && !value->is_null())
        value->get_to(destination);
}

Luau::FunctionParameterDocumentation parseDocumentationParameter(const json& j)
{
    std::string name;
    std::string documentation;
    parseOptionalString(j, "name", name);
    parseOptionalString(j, "documentation", documentation);
    return Luau::FunctionParameterDocumentation{name, documentation};
}

void parseDocumentationContents(
    std::string_view contents, const std::string& sourceName, Luau::DocumentationDatabase& database, Client* client, bool overwriteExisting,
    DocumentationMetadataMap* metadataTarget)
{
    auto& catalogMetadata = metadataTarget ? *metadataTarget : client->documentationMetadata;
    try
    {
        auto docs = json::parse(contents);
        for (auto& [symbol, info] : docs.items())
        {
            if (!overwriteExisting && database.find(symbol))
                continue;

            std::string documentation;
            std::string learnMoreLink;
            std::string codeSample;
            parseOptionalString(info, "documentation", documentation);
            parseOptionalString(info, "learn_more_link", learnMoreLink);
            parseOptionalString(info, "code_sample", codeSample);
            catalogMetadata.erase(symbol);
            DocumentationMetadata metadata;
            if (auto readOnly = info.find("read_only"); readOnly != info.end() && readOnly->is_boolean())
                metadata.readOnly = readOnly->get<bool>();
            if (auto deprecated = info.find("deprecated"); deprecated != info.end() && deprecated->is_boolean())
                metadata.deprecated = deprecated->get<bool>();
            parseOptionalString(info, "deprecation", metadata.deprecation);
            parseOptionalString(info, "default", metadata.documentedDefault);
            if (auto notes = info.find("notes"); notes != info.end() && notes->is_array())
                notes->get_to(metadata.notes);
            if (auto sources = info.find("documentation_sources"); sources != info.end() && sources->is_object())
                for (const auto& [field, source] : sources->items())
                    if (source.is_string())
                        metadata.documentationSources.emplace(field, source.get<std::string>());
            if (!metadata.documentationSources.empty() || metadata.readOnly || metadata.deprecated || !metadata.deprecation.empty() || !metadata.documentedDefault.empty() ||
                !metadata.notes.empty())
                catalogMetadata.emplace(symbol, std::move(metadata));
            if (info.contains("keys"))
            {
                Luau::DenseHashMap<std::string, Luau::DocumentationSymbol> keys{};
                for (auto& [k, v] : info.at("keys").items())
                    keys[k] = v;
                database[symbol] = Luau::TableDocumentation{documentation, keys, learnMoreLink, codeSample};
            }
            else if (info.contains("overloads"))
            {
                Luau::DenseHashMap<std::string, Luau::DocumentationSymbol> overloads{};
                for (auto& [sig, sym] : info.at("overloads").items())
                    overloads[sig] = sym;
                database[symbol] = Luau::OverloadedFunctionDocumentation{overloads};
            }
            else if (info.contains("params") || info.contains("returns"))
            {
                std::vector<Luau::FunctionParameterDocumentation> parameters;
                std::vector<std::string> returns;
                if (info.contains("params"))
                {
                    for (auto& param : info.at("params"))
                        parameters.push_back(parseDocumentationParameter(param));
                }
                if (info.contains("returns"))
                    info.at("returns").get_to(returns);
                database[symbol] = Luau::FunctionDocumentation{documentation, parameters, returns, learnMoreLink, codeSample};
            }
            else
                database[symbol] = Luau::BasicDocumentation{documentation, learnMoreLink, codeSample};
        }
    }
    catch (const std::exception& e)
    {
        client->log(logging::Level::Error, "other", "Failed to load documentation database for " + sourceName + ": " + e.what());
        client->sendWindowMessage(lsp::MessageType::Error, "Failed to load documentation database: " + std::string(e.what()));
    }
}

void parseDocumentation(const std::vector<std::string>& documentationFiles, Luau::DocumentationDatabase& database, Client* client)
{
    if (documentationFiles.empty())
    {
        client->log(logging::Level::Warning, "other", "No documentation file given. Documentation will not be provided");
        return;
    }

    for (auto& documentationFile : documentationFiles)
    {
        auto resolvedFilePath = resolvePath(documentationFile);
        if (auto contents = Luau::FileUtils::readFile(resolvedFilePath))
            parseDocumentationContents(*contents, resolvedFilePath, database, client);
        else
        {
            client->log(logging::Level::Error, "other", "Failed to read documentation file for " + resolvedFilePath + ". Documentation will not be provided");
            client->sendWindowMessage(lsp::MessageType::Error, "Failed to read documentation file. Documentation will not be provided");
        }
    }
}

static std::optional<PrintedDocumentation> lookupDocumentation(const Luau::DocumentationDatabase& database,
    const Luau::DocumentationSymbol& symbol, const DocumentationMetadataMap* metadata, const Luau::DocumentationDatabase* fallback,
    const DocumentationMetadataMap* fallbackMetadata)
{
    auto documentation = database.find(symbol);
    const auto* selectedMetadata = metadata;
    if (!documentation && fallback)
    {
        documentation = fallback->find(symbol);
        selectedMetadata = fallbackMetadata;
    }
    if (documentation)
    {
        PrintedDocumentation result;
        if (auto* basic = documentation->get_if<Luau::BasicDocumentation>())
        {
            result.markdown = basic->documentation;
            if (!basic->learnMoreLink.empty())
                result.learnMoreLink = basic->learnMoreLink;
            result.codeSample = basic->codeSample;
        }
        else if (auto* func = documentation->get_if<Luau::FunctionDocumentation>())
        {
            result.markdown = func->documentation;
            if (!func->learnMoreLink.empty())
                result.learnMoreLink = func->learnMoreLink;
            result.codeSample = func->codeSample;
        }
        else if (auto* overloaded = documentation->get_if<Luau::OverloadedFunctionDocumentation>())
        {
            if (overloaded->overloads.size() > 0)
            {
                // Use the first overload
                if (auto firstOverloadDocs = lookupDocumentation(
                        database, overloaded->overloads.begin()->second, metadata, fallback, fallbackMetadata))
                    result = *firstOverloadDocs;

                auto remainingOverloads = overloaded->overloads.size() - 1;
                result.markdown += "\n\n*+" + std::to_string(remainingOverloads) + " overload" + (remainingOverloads == 1 ? "*" : "s*");
            }
        }
        else if (auto* tbl = documentation->get_if<Luau::TableDocumentation>())
        {
            result.markdown = tbl->documentation;
            if (!tbl->learnMoreLink.empty())
                result.learnMoreLink = tbl->learnMoreLink;
            result.codeSample = tbl->codeSample;
        }
        if (selectedMetadata)
            if (auto entry = selectedMetadata->find(symbol); entry != selectedMetadata->end())
            {
                result.readOnly = entry->second.readOnly;
                result.deprecated = entry->second.deprecated;
                result.deprecation = entry->second.deprecation;
                result.documentedDefault = entry->second.documentedDefault;
                result.notes = entry->second.notes;
            }
        if (result.readOnly)
        {
            constexpr std::string_view readOnlyParagraph = "Read only at runtime.";
            if (result.markdown == readOnlyParagraph)
                result.markdown.clear();
            else if (result.markdown.size() >= readOnlyParagraph.size() + 2 &&
                     result.markdown.compare(result.markdown.size() - readOnlyParagraph.size(), readOnlyParagraph.size(), readOnlyParagraph) == 0 &&
                     result.markdown.compare(result.markdown.size() - readOnlyParagraph.size() - 2, 2, "\n\n") == 0)
                result.markdown.erase(result.markdown.size() - readOnlyParagraph.size() - 2);
        }
        return result;
    }

    return std::nullopt;
}

std::optional<Luau::DocumentationSymbol> getTypeDocumentationSymbol(Luau::TypeId type)
{
    type = Luau::follow(type);
    if (Luau::is<Luau::TableType, Luau::ExternType, Luau::FunctionType, Luau::IntersectionType>(type))
        return type->documentationSymbol;
    if (const auto unionType = Luau::get<Luau::UnionType>(type))
    {
        std::optional<Luau::DocumentationSymbol> symbol;
        for (Luau::TypeId option : unionType->options)
        {
            option = Luau::follow(option);
            if (const auto primitive = Luau::get<Luau::PrimitiveType>(option); primitive && primitive->type == Luau::PrimitiveType::NilType)
                continue;
            const auto candidate = getTypeDocumentationSymbol(option);
            if (!candidate || (symbol && symbol != candidate))
                return std::nullopt;
            symbol = candidate;
        }
        return symbol;
    }
    return std::nullopt;
}

std::optional<PrintedDocumentation> getDocumentation(const Luau::DocumentationDatabase& database, const Luau::DocumentationSymbol& symbol,
    const DocumentationMetadataMap* metadata)
{
    return lookupDocumentation(database, symbol, metadata, nullptr, nullptr);
}

std::string renderDocumentation(const PrintedDocumentation& documentation, bool includeReadOnly)
{
    std::string result = documentation.markdown;
    if (documentation.deprecated)
    {
        const std::string warning = documentation.deprecation.empty() ? "**Deprecated**" : "**Deprecated** " + documentation.deprecation;
        result = result.empty() ? warning : warning + "\n\n" + result;
    }
    if (!documentation.codeSample.empty())
        result += "\n\n" + codeBlock("luau", documentation.codeSample);
    if (includeReadOnly && documentation.readOnly)
    {
        if (!result.empty())
            result += "\n\n";
        result += "Read only at runtime.";
    }
    if (documentation.learnMoreLink)
        result += "\n\n[Learn More](" + *documentation.learnMoreLink + ")";
    return result;
}

/// Returns a markdown string of the provided documentation
/// If we can't find any documentation for the given symbol, then we return nullopt
std::optional<std::string> printDocumentation(const Luau::DocumentationDatabase& database, const Luau::DocumentationSymbol& symbol)
{
    auto documentation = getDocumentation(database, symbol);
    if (!documentation)
        return std::nullopt;

    return renderDocumentation(*documentation);
}

std::string printMoonwaveDocumentation(const std::vector<std::string>& comments)
{
    if (comments.empty())
        return "";

    std::string result;
    std::vector<std::string> fields{};
    std::vector<std::string> params{};
    std::vector<std::string> returns{};
    std::vector<std::string> throws{};

    for (auto& comment : comments)
    {
        if (Luau::startsWith(comment, "@param "))
            params.emplace_back(comment);
        else if (Luau::startsWith(comment, "@return "))
            returns.emplace_back(comment);
        else if (Luau::startsWith(comment, "@error "))
            throws.emplace_back(comment);
        else if (Luau::startsWith(comment, "@field "))
            fields.emplace_back(comment);
        else if (comment == "@private")
            result += "**Private**\n";
        else if (comment == "@yields")
            result += "**Yields**\n";
        else if (comment == "@unreleased")
            result += "**Unreleased**\n";
        else if (comment == "@server")
            result += "**Server**\n";
        else if (comment == "@client")
            result += "**Client**\n";
        else if (comment == "@plugin")
            result += "**Plugin**\n";
        else if (comment == "@readonly")
            result += "**Read Only**\n";
        else if (Luau::startsWith(comment, "@deprecated "))
        {
            result += "**Deprecated** ";

            auto description = comment.substr(12);
            auto version = description;

            if (auto space = description.find(' '); space != std::string::npos)
            {
                version = description.substr(0, space);
                description = description.substr(space);
            }

            if (version == description)
                result += "`" + version + "`" + "\n";
            else
                result += "`" + version + "`" + description + "\n";
        }
        else if (Luau::startsWith(comment, "@since "))
            result += "**Since** `" + comment.substr(7) + "`\n";
        else if (comment == "@ignore" || Luau::startsWith(comment, "@tag ") || Luau::startsWith(comment, "@within ") ||
                 Luau::startsWith(comment, "@class ") || Luau::startsWith(comment, "@function ") || Luau::startsWith(comment, "@method ") ||
                 Luau::startsWith(comment, "@prop ") || Luau::startsWith(comment, "@interface ") || Luau::startsWith(comment, "@type ") ||
                 Luau::startsWith(comment, "@__index ") || Luau::startsWith(comment, "@external "))
            // Ignore
            continue;
        else
            result += comment + "\n";
    }

    if (!fields.empty())
    {
        result += "\n\n**Fields**\n";
        for (auto& field : fields)
        {
            auto fieldText = field.substr(7);

            // Parse name
            auto fieldName = fieldText;
            if (auto space = fieldText.find(' '); space != std::string::npos)
            {
                fieldName = fieldText.substr(0, space);
                fieldText = fieldText.substr(space);
            }

            if (fieldText == fieldName)
                result += "\n- `" + fieldName + "`";
            else
                result += "\n- `" + fieldName + "`" + fieldText;
        }
    }

    if (!params.empty())
    {
        result += "\n\n**Parameters**\n";
        for (auto& param : params)
        {
            auto paramText = param.substr(7);

            // Parse name
            auto paramName = paramText;
            if (auto space = paramText.find(' '); space != std::string::npos)
            {
                paramName = paramText.substr(0, space);
                paramText = paramText.substr(space);
            }

            if (paramText == paramName)
                result += "\n- `" + paramName + "`";
            else
                result += "\n- `" + paramName + "`" + paramText;
        }
    }

    if (!returns.empty())
    {
        result += "\n\n**Returns**\n";
        for (auto& ret : returns)
        {
            auto returnText = ret.substr(8);

            // Parse return type
            auto retType = returnText;
            if (auto delim = returnText.find(" --"); delim != std::string::npos)
            {
                retType = returnText.substr(0, delim);
                returnText = returnText.substr(delim);
            }

            if (!retType.empty() && retType != returnText)
                result += "\n- `" + retType + "`" + returnText;
            else
                result += "\n- " + returnText;
        }
    }

    if (!throws.empty())
    {
        result += "\n\n**Throws**\n";
        for (auto& thr : throws)
        {
            auto throwText = thr.substr(7);

            // Parse throw type
            auto throwType = throwText;
            if (auto delim = throwText.find(" --"); delim != std::string::npos)
            {
                throwType = throwText.substr(0, delim);
                throwText = throwText.substr(delim);
            }

            if (!throwType.empty() && throwType != throwText)
                result += "\n- `" + throwType + "`" + throwText;
            else
                result += "\n- " + throwText;
        }
    }

    return result;
}

struct AttachCommentsVisitor : public Luau::AstVisitor
{
    Luau::Position pos;
    std::vector<Luau::Comment> moduleComments; // A list of all comments in the module
    Luau::Position closestPreviousNode{0, 0};

    explicit AttachCommentsVisitor(const Luau::Location node, std::vector<Luau::Comment> moduleComments)
        : pos(node.begin)
        , moduleComments(std::move(moduleComments))
    {
    }

    std::vector<Luau::Comment> attachComments()
    {
        std::vector<Luau::Comment> candidates{};

        // Gather candidate comments (between previous node and target)
        for (auto& comment : moduleComments)
            // The comment needs to be present before the node for it to be attached
            if (comment.location.begin <= pos)
                // They should be after the closest previous node
                if (comment.location.begin >= closestPreviousNode)
                    candidates.emplace_back(comment);

        if (candidates.empty())
            return {};

        // Sort by end position descending (closest to target first)
        std::sort(candidates.begin(), candidates.end(),
            [](const Luau::Comment& a, const Luau::Comment& b)
            {
                return a.location.end > b.location.end;
            });

        // Filter to only adjacent comments
        // A comment is adjacent if there's no blank line between it and the target
        std::vector<Luau::Comment> result{};
        unsigned int adjacentLine = pos.line;

        for (const auto& comment : candidates)
        {
            if (comment.location.end.line + 1 >= adjacentLine)
            {
                result.emplace_back(comment);
                adjacentLine = comment.location.begin.line;
            }
            else
                break;
        }

        // Reverse to restore chronological order
        std::reverse(result.begin(), result.end());
        return result;
    }

    bool visit(Luau::AstExprTable* tbl) override
    {
        if (tbl->location.begin >= pos)
            return false;
        if (tbl->location.begin > closestPreviousNode)
            closestPreviousNode = tbl->location.begin;

        for (Luau::AstExprTable::Item item : tbl->items)
        {
            if (item.value->location.begin >= pos)
                continue;
            if (item.value->location.begin > closestPreviousNode)
                closestPreviousNode = item.value->location.begin;
            item.value->visit(this);
            if (item.value->location.end <= pos && item.value->location.end > closestPreviousNode)
                closestPreviousNode = item.value->location.end;
        }

        return false;
    }

    bool visit(Luau::AstTypeTable* tbl) override
    {
        if (tbl->location.begin >= pos)
            return false;
        if (tbl->location.begin > closestPreviousNode)
            closestPreviousNode = tbl->location.begin;

        for (Luau::AstTableProp item : tbl->props)
        {
            if (item.type->location.begin >= pos)
                continue;
            if (item.type->location.begin > closestPreviousNode)
                closestPreviousNode = item.type->location.begin;
            item.type->visit(this);
            if (item.type->location.end <= pos && item.type->location.end > closestPreviousNode)
                closestPreviousNode = item.type->location.end;
        }

        return false;
    }

    bool visit(Luau::AstStatDeclareExternType* klass) override
    {
        if (klass->location.begin >= pos)
            return false;
        if (klass->location.begin > closestPreviousNode)
            closestPreviousNode = klass->location.begin;

        for (const auto& item : klass->props)
        {
            if (item.ty->location.begin >= pos)
                continue;
            closestPreviousNode = std::max(closestPreviousNode, item.ty->location.begin);
            item.ty->visit(this);
            if (item.ty->location.end <= pos)
                closestPreviousNode = std::max(closestPreviousNode, item.ty->location.end);
        }

        return false;
    }

    bool visit(Luau::AstStatBlock* block) override
    {
        // If the position is after the block, then it can be ignored
        // If the position is within the block, then we know we can cut anything before the block,
        // so set the previous node location to the block entry
        if (block->location.begin >= pos)
            return false;
        if (block->location.begin > closestPreviousNode)
            closestPreviousNode = block->location.begin;

        for (Luau::AstStat* stat : block->body)
        {
            if (stat->location.begin >= pos)
                continue;
            stat->visit(this);
            if (stat->location.end <= pos && stat->location.end > closestPreviousNode)
                closestPreviousNode = stat->location.end;
        }

        return false;
    }

    bool visit(Luau::AstType* ty) override
    {
        return true;
    }

    bool visit(Luau::AstTypePack* ty) override
    {
        return true;
    }
};

std::vector<Luau::Comment> getCommentLocations(const Luau::SourceModule* module, const Luau::Location& node)
{
    if (!module)
        return {};

    AttachCommentsVisitor visitor{node, module->commentLocations};
    visitor.visit(module->root);
    return visitor.attachComments();
}

/// Get all moonwave-style documentation comments
/// Performs transformations so that the comments are normalised to lines inside of it (i.e., trimming whitespace, removing comment start/end)
std::vector<std::string> WorkspaceFolder::getComments(const Luau::ModuleName& moduleName, const Luau::Location& node)
{
    Luau::SourceModule* sourceModule;
    TextDocumentPtr textDocument{nullptr};

    if (auto it = definitionsFileState.find(moduleName); it != definitionsFileState.end())
    {
        sourceModule = &it->second.sourceModule;
        textDocument = TextDocumentPtr(&it->second.textDocument);
    }
    else
    {
        sourceModule = frontend.getSourceModule(moduleName);
        if (!sourceModule)
            return {};

        textDocument = fileResolver.getOrCreateTextDocumentFromModuleName(moduleName);
        if (!textDocument)
            return {};
    }

    auto commentLocations = getCommentLocations(sourceModule, node);
    if (commentLocations.empty())
        return {};

    std::vector<std::string> comments{};
    for (auto& comment : commentLocations)
    {
        if (comment.type == Luau::Lexeme::Type::BrokenComment)
            continue;

        auto commentText = textDocument->getText(
            lsp::Range{textDocument->convertPosition(comment.location.begin), textDocument->convertPosition(comment.location.end)});

        // Trim whitespace
        trim(commentText);

        // Parse the comment text for information
        if (comment.type == Luau::Lexeme::Type::Comment)
        {
            if (Luau::startsWith(commentText, "--- "))
            {
                comments.emplace_back(commentText.substr(4));
            }
            else if (commentText == "---")
            {
                comments.emplace_back("\n");
            }
        }
        else if (comment.type == Luau::Lexeme::Type::BlockComment)
        {
            const size_t openingBracket = commentText.find_first_not_of('=', 3);
            if (Luau::startsWith(commentText, "--[") && openingBracket != std::string::npos && commentText[openingBracket] == '[')
            {
                // Ignore delimiter-only lines, including delimiters with any number of equals signs.
                std::string start_string = commentText.substr(0, openingBracket + 1);
                std::string end_string = "]" + std::string(openingBracket - 3, '=') + "]";

                // Parse each line separately
                for (auto& line : Luau::split(commentText, '\n'))
                {
                    auto lineText = std::string(line);
                    trim_end(lineText);

                    auto trimmedLineText = std::string(line);
                    trim(trimmedLineText);
                    if (trimmedLineText == start_string || trimmedLineText == end_string)
                        continue;
                    comments.emplace_back(lineText);
                }

                // Trim common indentation, but ignore empty lines
                size_t indentLevel = std::string::npos;
                for (auto& line : comments)
                {
                    if (line == "")
                        continue;
                    indentLevel = std::min(indentLevel, line.find_first_not_of(" \n\r\t"));
                }
                for (auto& line : comments)
                {
                    if (line == "")
                        continue;
                    line.erase(0, indentLevel);
                }
            }
        }
    }

    return comments;
}

std::optional<PrintedDocumentation> WorkspaceFolder::documentationForSymbol(const Luau::DocumentationSymbol& symbol) const
{
    return lookupDocumentation(
        client->documentation, symbol, &client->documentationMetadata, &bundledDocumentation, &bundledDocumentationMetadata);
}

std::optional<std::string> WorkspaceFolder::printDocumentationForSymbol(const Luau::DocumentationSymbol& symbol) const
{
    if (auto docs = lookupDocumentation(client->documentation, symbol, nullptr, &bundledDocumentation, nullptr))
        return renderDocumentation(*docs);
    return std::nullopt;
}

const DocumentationMetadata* WorkspaceFolder::documentationMetadataForSymbol(const Luau::DocumentationSymbol& symbol) const
{
    const auto& metadata = client->documentation.find(symbol) ? client->documentationMetadata : bundledDocumentationMetadata;
    const auto entry = metadata.find(symbol);
    return entry == metadata.end() ? nullptr : &entry->second;
}

std::optional<std::string> WorkspaceFolder::getDocumentationForType(const Luau::TypeId ty)
{
    auto followedTy = Luau::follow(ty);
    if (auto ftv = Luau::get<Luau::FunctionType>(followedTy); ftv && ftv->definition && ftv->definition->definitionModuleName)
    {
        return printMoonwaveDocumentation(getComments(ftv->definition->definitionModuleName.value(), ftv->definition->definitionLocation));
    }
    else if (auto ttv = Luau::get<Luau::TableType>(followedTy); ttv && !ttv->definitionModuleName.empty())
    {
        return printMoonwaveDocumentation(getComments(ttv->definitionModuleName, ttv->definitionLocation));
    }
    else if (auto etv = Luau::get<Luau::ExternType>(followedTy); etv && !etv->definitionModuleName.empty() && etv->definitionLocation)
    {
        return printMoonwaveDocumentation(getComments(etv->definitionModuleName, *etv->definitionLocation));
    }
    return std::nullopt;
}

std::optional<Luau::DocumentationSymbol> WorkspaceFolder::getDefinitionTypeDocumentationSymbol(
    const Luau::ScopePtr& scope, const std::string& name) const
{
    for (auto current = scope; current; current = current->parent)
    {
        if (current->privateTypeBindings.count(name))
            return std::nullopt;
        if (!current->exportedTypeBindings.count(name))
            continue;
        if (const auto declarations = definitionTypeDocumentation.find(current.get());
            declarations != definitionTypeDocumentation.end() && declarations->second.scope.lock() == current)
            if (const auto symbol = declarations->second.symbols.find(name); symbol != declarations->second.symbols.end())
                return symbol->second;
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<std::string> WorkspaceFolder::getDocumentationForTypeReference(const Luau::ModuleName& moduleName, const Luau::ScopePtr& scope,
    const std::optional<Luau::AstName>& prefix, const Luau::Name& typeName, bool forAutocomplete)
{
    if (prefix)
    {
        auto importedModuleName = lookupImportedModule(*scope, prefix->value);
        if (!importedModuleName)
            return std::nullopt;
        auto importedModule = getModule(*importedModuleName, /* forAutocomplete: */ forAutocomplete);
        if (!importedModule)
            return std::nullopt;
        if (const auto it = importedModule->exportedTypeBindings.find(typeName);
            it != importedModule->exportedTypeBindings.end() && it->second.definitionLocation)
            return printMoonwaveDocumentation(getComments(*importedModuleName, *it->second.definitionLocation));
        return std::nullopt;
    }
    else
    {
        if (const auto symbol = getDefinitionTypeDocumentationSymbol(scope, typeName))
            if (auto documentation = printDocumentationForSymbol(*symbol); documentation && !documentation->empty())
                return documentation;
        auto typeLocation = lookupTypeLocation(*scope, typeName);
        if (!typeLocation)
            return std::nullopt;
        return printMoonwaveDocumentation(getComments(moduleName, *typeLocation));
    }
}

std::optional<std::string> WorkspaceFolder::getDocumentationForAstNode(
    const Luau::ModuleName& moduleName, const Luau::AstNode* node, const Luau::ScopePtr scope)
{
    if (auto ref = node->as<Luau::AstTypeReference>())
    {
        auto config = client->getConfiguration(rootUri);
        return getDocumentationForTypeReference(
            moduleName, scope, ref->prefix, ref->name.value, /* forAutocomplete= */ config.hover.strictDatamodelTypes);
    }
    else if (auto alias = node->as<Luau::AstStatTypeAlias>())
    {
        return printMoonwaveDocumentation(getComments(moduleName, alias->location));
    }
    return std::nullopt;
}
