#pragma once

#include "Platform/luduvo/context/LuduvoContextStore.hpp"
#include "Luau/Ast.h"
#include "Protocol/Base.hpp"
#include <functional>
#include <map>
#include <set>

namespace luduvo
{
constexpr int kSchemaIndexFormatVersion = 7;
struct SchemaField
{
    std::string name;
    std::string type = "any";
    std::string expression;
    unsigned line = 0;
    unsigned column = 0;
    bool optional = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SchemaField, name, type, expression, line, column, optional)

struct EventSchema
{
    std::string name;
    std::string direction;
    unsigned line = 0;
    std::vector<SchemaField> fields;
    bool columnsComplete = false;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(EventSchema, name, direction, line, fields, columnsComplete)

struct ComponentSchema
{
    enum class Form
    {
        Unknown,
        Tag,
        Value,
        Record,
    };
    std::string name;
    unsigned line = 0;
    Form form = Form::Unknown;
    std::string scope;
    bool singleton = false;
    std::optional<SchemaField> value;
    std::vector<SchemaField> fields;
    std::map<std::string, std::vector<SchemaField>> signals;
};
NLOHMANN_JSON_SERIALIZE_ENUM(ComponentSchema::Form,
    {{ComponentSchema::Form::Unknown, "unknown"}, {ComponentSchema::Form::Tag, "tag"}, {ComponentSchema::Form::Value, "value"},
        {ComponentSchema::Form::Record, "record"}})
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ComponentSchema, name, line, form, scope, singleton, value, fields, signals)

struct NetDeclaration
{
    std::string name;
    std::string direction;
    unsigned line = 0;
    unsigned column = 0;
    std::optional<std::map<std::string, std::string>> fields;
    std::optional<bool> reliable;
    std::optional<std::string> timing;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(NetDeclaration, name, direction, line, column, fields, reliable, timing)

struct ScriptSchema
{
    std::string path;
    std::string fingerprint;
    int64_t updatedAt = 0;
    bool unsaved = false;
    bool builtin = false;
    std::vector<EventSchema> events;
    std::vector<NetDeclaration> messages;
    std::vector<ComponentSchema> components;
    std::vector<SchemaField> handles;
    std::vector<std::string> imports;
    std::vector<std::string> warnings;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ScriptSchema, path, fingerprint, updatedAt, unsaved, builtin, events, messages, components, handles, imports, warnings)

struct SchemaAttachment
{
    uint64_t nodeId = 0;
    uint64_t instanceId = 0;
    std::string path;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SchemaAttachment, nodeId, instanceId, path)

struct ProjectSchemas
{
    int formatVersion = kSchemaIndexFormatVersion;
    std::string projectId;
    std::string projectName;
    std::string directory;
    int64_t updatedAt = 0;
    int64_t capturedAt = 0;
    int64_t liveHierarchyCapturedAt = 0;
    WorldDumpSource inputSource;
    bool fresh = false;
    nlohmann::json captureDetails; // Runtime view from the context store.
    std::map<std::string, ScriptSchema> scripts;
    std::map<std::string, std::vector<SchemaAttachment>> attachments;
    std::map<std::string, std::vector<std::string>> capturedHandles;
    std::string exportPath;
    std::string exportState = "not configured";
    int64_t exportedAt = 0;
    std::string exportError;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ProjectSchemas, formatVersion, projectId, projectName, directory, updatedAt, capturedAt, liveHierarchyCapturedAt, inputSource,
    fresh, scripts, attachments, capturedHandles, exportPath, exportState, exportedAt, exportError)

struct FieldObservation
{
    SchemaField field;
    std::string script;
    bool unsaved = false;
};

// Shared lexical resolution for extraction and analysis overlays. Mutable aliases
// are deliberately excluded; type checking remains responsible for their behavior.
class SchemaSyntax
{
    std::map<const Luau::AstLocal*, const Luau::AstExpr*> aliases;
    std::set<const Luau::AstLocal*> assigned;

public:
    explicit SchemaSyntax(Luau::AstStatBlock* root);
    const Luau::AstExpr* value(const Luau::AstExpr* expression) const;
    std::optional<std::string> symbol(const Luau::AstExpr* expression) const;
};

std::string_view eventFieldValueType(std::string_view name);
std::string_view eventFieldTypeNames();
std::string schemaFingerprint(std::string_view source);
ScriptSchema extractScriptSchema(const std::string& path, std::string_view source, bool unsaved = false);
std::vector<NetDeclaration> extractNetDeclarations(Luau::AstStatBlock* root, const SchemaSyntax& syntax);
std::optional<std::string> netDeclarationConflict(const NetDeclaration& a, const NetDeclaration& b);
std::map<std::string, const ComponentSchema*> visibleComponentSchemas(const ProjectSchemas& project, bool clientScript);
std::set<std::string> eventSchemaNames(const ProjectSchemas& project);
bool hasCompleteEventSchema(const ProjectSchemas& project, const std::set<std::string>& names);
std::vector<FieldObservation> eventSchemaFields(const ProjectSchemas& project, const std::set<std::string>& names);
std::vector<FieldObservation> handleSchemaFields(const ProjectSchemas& project, const std::string& script, bool capturedOnly = false);
std::string projectTypesPath(const std::string& projectDirectory);
bool importsProjectTypes(const ScriptSchema& script, const std::string& exportPath);
std::string schemaIndexPath(const std::string& stateDirectory, const std::string& projectId);
std::optional<ProjectSchemas> loadProjectSchemas(const std::string& stateDirectory, const std::string& projectId);
using SchemaSourceReader = std::function<std::optional<std::string>(const std::string&)>;
ProjectSchemas collectProjectSchemas(const ContextProject& project, const std::optional<WorldDumpSnapshot>& snapshot,
    const ProjectSchemas* previous = nullptr, const SchemaSourceReader& reader = {}, const std::string& coreDirectory = {});
bool publishProjectSchemas(const std::string& stateDirectory, const ProjectSchemas& project, std::string* error = nullptr);
int64_t schemaTimeNow();
} // namespace luduvo
