#include "Platform/luduvo/diagnostics/LuduvoCustomDiagnostics.hpp"

#include "Luau/Ast.h"
#include "Platform/luduvo/schema/LuduvoSchemaTypes.hpp"

#include <algorithm>

namespace luduvo::diagnostics
{
namespace
{
bool missingEventColumn(Luau::TypeId type, const std::string& name, std::vector<Luau::TypeId> visited = {})
{
    type = Luau::follow(type);
    if (std::find(visited.begin(), visited.end(), type) != visited.end())
        return false;
    visited.push_back(type);
    if (const auto options = Luau::get<Luau::UnionType>(type))
        return !options->options.empty() && std::all_of(options->options.begin(), options->options.end(),
                                                [&](auto option)
                                                {
                                                    return missingEventColumn(option, name, visited);
                                                });
    if (const auto parts = Luau::get<Luau::IntersectionType>(type))
        return !parts->parts.empty() && std::all_of(parts->parts.begin(), parts->parts.end(),
                                            [&](auto part)
                                            {
                                                return missingEventColumn(part, name, visited);
                                            });
    const auto external = Luau::get<Luau::ExternType>(type);
    if (!external || external->name != "EventTable" || Luau::lookupExternTypeProp(external, name))
        return false;
    const auto metadata = luduvo::SchemaTypes::metadata(type);
    return metadata && luduvo::hasCompleteEventSchema(*metadata->project, metadata->names);
}

struct EventColumnVisitor : Luau::AstVisitor
{
    const LuduvoDiagnosticContext& context;
    DiagnosticReporter& reporter;
    EventColumnVisitor(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
        : context(context)
        , reporter(reporter)
    {
    }

    void check(const Luau::AstExpr* receiver, const std::string& name, const Luau::Location& access, const Luau::Location& location)
    {
        const auto type = context.expressionType(receiver);
        if (type && !context.hasTypeErrorAt(access) && missingEventColumn(*type, name))
            reporter.report(location, "Event table has no registered column '" + name + "'.");
    }
    bool visit(Luau::AstExprIndexName* expression) override
    {
        check(expression->expr, expression->index.value, expression->location, expression->indexLocation);
        return true;
    }
    bool visit(Luau::AstExprIndexExpr* expression) override
    {
        if (const auto key = expression->index->as<Luau::AstExprConstantString>())
            check(expression->expr, std::string(key->value.data, key->value.size), expression->location, key->location);
        return true;
    }
};

bool readOnlyEventType(Luau::TypeId type, std::vector<Luau::TypeId> visited = {})
{
    type = Luau::follow(type);
    if (std::find(visited.begin(), visited.end(), type) != visited.end())
        return false;
    visited.push_back(type);
    if (const auto options = Luau::get<Luau::UnionType>(type))
        return !options->options.empty() && std::all_of(options->options.begin(), options->options.end(),
                                                [&](auto option)
                                                {
                                                    return readOnlyEventType(option, visited);
                                                });
    if (const auto external = Luau::get<Luau::ExternType>(type))
        return external->name == "EventTable" || external->name == "EventColumn" ||
               (external->parent && readOnlyEventType(*external->parent, visited));
    return false;
}
struct EventWriteVisitor : Luau::AstVisitor
{
    const LuduvoDiagnosticContext& context;
    DiagnosticReporter& reporter;
    EventWriteVisitor(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
        : context(context)
        , reporter(reporter)
    {
    }
    void check(const Luau::AstExpr* target)
    {
        const Luau::AstExpr* receiver = nullptr;
        if (const auto member = target->as<Luau::AstExprIndexName>())
            receiver = member->expr;
        else if (const auto index = target->as<Luau::AstExprIndexExpr>())
            receiver = index->expr;
        if (receiver)
            if (const auto type = context.expressionType(receiver); type && readOnlyEventType(*type) && !context.hasTypeErrorAt(target->location))
                reporter.report(target->location, "EventTable members and EventColumn rows are read-only.");
    }
    bool visit(Luau::AstStatAssign* statement) override
    {
        for (const auto target : statement->vars)
            check(target);
        return true;
    }
    bool visit(Luau::AstStatCompoundAssign* statement) override
    {
        check(statement->var);
        return true;
    }
};

struct ComponentPresenceVisitor : Luau::AstVisitor
{
    const LuduvoDiagnosticContext& context;
    DiagnosticReporter& reporter;

    ComponentPresenceVisitor(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
        : context(context)
        , reporter(reporter)
    {
    }

    void check(const Luau::AstExpr* expression)
    {
        if (const auto group = expression->as<Luau::AstExprGroup>())
            return check(group->expr);
        if (const auto unary = expression->as<Luau::AstExprUnary>(); unary && unary->op == Luau::AstExprUnary::Op::Not)
            return check(unary->expr);

        const Luau::AstExpr* receiver = nullptr;
        std::string_view name;
        if (const auto member = expression->as<Luau::AstExprIndexName>())
        {
            receiver = member->expr;
            name = member->index.value;
        }
        else if (const auto index = expression->as<Luau::AstExprIndexExpr>())
            if (const auto key = index->index->as<Luau::AstExprConstantString>())
            {
                receiver = index->expr;
                name = {key->value.data, key->value.size};
            }

        // API 58 Entity.Position returns Vector3.Zero even when Position is absent.
        if (!receiver || name != "Position")
            return;
        const auto type = context.expressionType(receiver);
        const auto entity = type ? Luau::get<Luau::ExternType>(Luau::follow(*type)) : nullptr;
        if (entity && entity->name == "Entity" && !context.hasTypeErrorAt(expression->location))
            reporter.report(expression->location, "Position returns a zero vector when absent. Use :Has(Component.Position) to test for the component.");
    }

    bool visit(Luau::AstStatIf* statement) override
    {
        check(statement->condition);
        return true;
    }
    bool visit(Luau::AstStatWhile* statement) override
    {
        check(statement->condition);
        return true;
    }
    bool visit(Luau::AstStatRepeat* statement) override
    {
        check(statement->condition);
        return true;
    }
    bool visit(Luau::AstExprIfElse* expression) override
    {
        check(expression->condition);
        return true;
    }
};

struct GlobalSelfVisitor : Luau::AstVisitor
{
    DiagnosticReporter& reporter;

    explicit GlobalSelfVisitor(DiagnosticReporter& reporter)
        : reporter(reporter)
    {
    }

    bool visit(Luau::AstExprGlobal* expression) override
    {
        if (std::string_view(expression->name.value) == "self")
            reporter.report(expression->location, "'self' is nil in scripts inside an autorun directory.");
        return false;
    }

    bool visit(Luau::AstStatAssign* statement) override
    {
        for (Luau::AstExpr* variable : statement->vars)
        {
            const auto global = variable->as<Luau::AstExprGlobal>();
            if (!global || std::string_view(global->name.value) != "self")
                variable->visit(this);
        }
        for (Luau::AstExpr* value : statement->values)
            value->visit(this);
        return false;
    }
};
} // namespace

void analyzeNetDeclarationConflicts(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
{
    const auto& input = context.diagnosticInput();
    if (!input.module || !input.module->getModuleScope()->lookup(Luau::AstName("Net")))
        return;
    SchemaSyntax syntax(input.sourceModule.root);
    const auto declarations = extractNetDeclarations(input.sourceModule.root, syntax);
    const auto current = normalizeContextPath(input.path.generic_u8string());
    for (const auto& declaration : declarations)
    {
        const auto compare = [&](const auto& candidates, const std::string& path)
        {
            for (const auto& other : candidates)
            {
                if (&other == &declaration || other.name != declaration.name)
                    continue;
                if (const auto difference = netDeclarationConflict(declaration, other))
                {
                    const Luau::Position position(declaration.line, declaration.column);
                    const auto uri = Uri::file(path);
                    const lsp::Position relatedPosition{other.line, 0};
                    reporter.report(Luau::Location(position, {position.line, position.column + 1}),
                        "Net message '" + declaration.name + "' conflicts with a declaration in " +
                            std::filesystem::u8path(path).filename().generic_u8string() + ":" + std::to_string(other.line + 1) + ". " + *difference + ".",
                        lsp::DiagnosticRelatedInformation{{uri, {relatedPosition, relatedPosition}}, "Conflicting Net declaration"});
                    return true;
                }
            }
            return false;
        };
        if (compare(declarations, current) || !input.project)
            continue;
        for (const auto& [path, script] : input.project->scripts)
            if (path != current && !script.builtin && compare(script.messages, path))
                break;
    }
}

void analyzeComponentPresence(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
{
    ComponentPresenceVisitor visitor(context, reporter);
    context.sourceModule().root->visit(&visitor);
}

void analyzeAutorunSelfAccess(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
{
    if (!context.isAutorunScript())
        return;

    GlobalSelfVisitor visitor(reporter);
    context.sourceModule().root->visit(&visitor);
}
void analyzeEventTableWrite(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
{
    EventWriteVisitor visitor(context, reporter);
    context.sourceModule().root->visit(&visitor);
}
void analyzeUnknownEventTableColumn(const LuduvoDiagnosticContext& context, DiagnosticReporter& reporter)
{
    EventColumnVisitor visitor(context, reporter);
    context.sourceModule().root->visit(&visitor);
}
} // namespace luduvo::diagnostics
