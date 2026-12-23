#include "Platform/luduvo/schema/LuduvoSchemaTypes.hpp"
#include "Platform/luduvo/diagnostics/LuduvoDiagnosticAdapter.hpp"
#include "Luau/ApplyTypeFunction.h"
#include "Luau/BuiltinTypeFunctions.h"
#include "Luau/Lexer.h"
#include "Luau/StringUtils.h"
#include "Luau/TypePack.h"
#include "LSP/Uri.hpp"
#include "Platform/luduvo/context/LuduvoContextReport.hpp"
#include "Platform/luduvo/schema/LuduvoSchemaEdits.hpp"
#include <filesystem>
#include <algorithm>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace
{
constexpr const char* kProjectComponent = "LuduvoProjectComponent";
}

namespace luduvo
{
namespace
{
using EventPayload = std::vector<std::pair<std::string, std::string>>;

std::optional<EventPayload> orderedEventPayload(const ProjectSchemas& project, const std::set<std::string>& names)
{
    std::optional<EventPayload> payload;
    std::set<std::string> found;
    for (const auto& script : project.scripts)
        for (const auto& event : script.second.events)
        {
            if (!names.count(event.name))
                continue;
            if (!event.columnsComplete)
                return std::nullopt;

            EventPayload fields;
            std::set<std::string> fieldNames;
            for (const auto& field : event.fields)
            {
                if (field.type == "any" || !fieldNames.insert(field.name).second)
                    return std::nullopt;
                fields.emplace_back(field.name, field.type);
            }
            if (payload && *payload != fields)
                return std::nullopt;
            payload = std::move(fields);
            found.insert(event.name);
        }
    return found == names ? payload : std::nullopt;
}

bool literalNames(Luau::TypeId type, std::set<std::string>& names)
{
    type = Luau::follow(type);
    if (const auto singleton = Luau::get<Luau::SingletonType>(type))
        if (const auto string = Luau::get<Luau::StringSingleton>(singleton))
        {
            names.insert(string->value);
            return true;
        }
    if (const auto options = Luau::get<Luau::UnionType>(type))
    {
        for (auto option : options->options)
            if (!literalNames(option, names))
                return false;
        return true;
    }
    if (const auto intersection = Luau::get<Luau::IntersectionType>(type))
    {
        bool found = false;
        for (auto part : intersection->parts)
        {
            part = Luau::follow(part);
            if (const auto primitive = Luau::get<Luau::PrimitiveType>(part); primitive && primitive->type == Luau::PrimitiveType::String)
                continue;
            if (!literalNames(part, names))
                return false;
            found = true;
        }
        return found;
    }
    return false;
}
std::string timestamp(int64_t value)
{
    return formatContextTimestamp(value);
}
std::string fileLink(const std::string& path, std::optional<unsigned> line = std::nullopt)
{
    if (path.empty())
        return "not available";
    std::string label;
    for (char character : path)
    {
        if (character == '\n' || character == '\r')
        {
            label += character == '\n' ? "\\n" : "\\r";
            continue;
        }
        if (std::string_view("\\[]`*_<>").find(character) != std::string_view::npos)
            label += '\\';
        label += character;
    }
    if (line)
        label += ":" + std::to_string(*line);
    return "[" + label + "](<" + Uri::file(path).toString() + (line ? "#L" + std::to_string(*line) : "") + ">)";
}
} // namespace
SchemaTypes::SchemaTypes(std::shared_ptr<const ProjectSchemas> project, Luau::ScopePtr environment, Luau::NotNull<Luau::BuiltinTypes> builtins)
    : project(std::move(project))
    , environment(std::move(environment))
    , builtins(builtins)
{
    lookup.name = "EventTableFor";
    lookup.reducer = [this](Luau::TypeId, const std::vector<Luau::TypeId>& arguments, const std::vector<Luau::TypePackId>&,
                         Luau::NotNull<Luau::TypeFunctionContext> context) -> Luau::TypeFunctionReductionResult<Luau::TypeId>
    {
        const auto base = this->environment->lookupType("EventTable");
        if (!base)
            return {this->builtins->anyType, Luau::Reduction::MaybeOk, {}, {}};
        if (arguments.empty())
            return {base->type, Luau::Reduction::MaybeOk, {}, {}};
        const auto name = Luau::follow(arguments[0]);
        if (Luau::isPending(name, context->solver))
            return {std::nullopt, Luau::Reduction::MaybeOk, {name}, {}};
        std::set<std::string> names;
        const auto known = eventSchemaNames(*this->project);
        if (!literalNames(name, names) || names.empty() ||
            std::any_of(names.begin(), names.end(),
                [&](const auto& item)
                {
                    return !known.count(item);
                }))
            return {base->type, Luau::Reduction::MaybeOk, {}, {}};
        return {combinedTable(names), Luau::Reduction::MaybeOk, {}, {}};
    };
    keyLookup.name = "EventTableKeys";
    keyLookup.reducer = [this](Luau::TypeId type, const std::vector<Luau::TypeId>& arguments, const std::vector<Luau::TypePackId>& packs,
                            Luau::NotNull<Luau::TypeFunctionContext> context) -> Luau::TypeFunctionReductionResult<Luau::TypeId>
    {
        auto result = lookup.reducer(type, arguments, packs, context);
        if (!result.result)
            return result;
        const auto data = metadata(*result.result);
        const auto table = Luau::get<Luau::ExternType>(Luau::follow(*result.result));
        result.result = data && hasCompleteEventSchema(*data->project, data->names) && table && table->indexer ? table->indexer->indexType
                                                                                                               : this->builtins->stringType;
        return result;
    };
    handleLookup.name = "HandlesFor";
    handleLookup.reducer = [this](Luau::TypeId, const std::vector<Luau::TypeId>& arguments, const std::vector<Luau::TypePackId>&,
                               Luau::NotNull<Luau::TypeFunctionContext> context) -> Luau::TypeFunctionReductionResult<Luau::TypeId>
    {
        const auto base = this->environment->lookup(Luau::AstName("handles"));
        if (!base || arguments.empty())
            return {base ? *base : this->builtins->anyType, Luau::Reduction::MaybeOk, {}, {}};
        const auto argument = Luau::follow(arguments[0]);
        if (Luau::isPending(argument, context->solver))
            return {std::nullopt, Luau::Reduction::MaybeOk, {argument}, {}};
        std::set<std::string> scripts;
        if (!literalNames(argument, scripts) || scripts.size() != 1)
            return {*base, Luau::Reduction::MaybeOk, {}, {}};
        const auto path = normalizeContextPath((std::filesystem::u8path(this->project->directory) / *scripts.begin()).generic_u8string());
        return {handleTable(path), Luau::Reduction::MaybeOk, {}, {}};
    };
}
std::string SchemaTypes::internalAlias(std::string_view helper)
{
    // Not lexable in source, so user aliases cannot collide with this binding.
    return "@luduvo/schema/" + std::string(helper);
}
Luau::TypeId SchemaTypes::valueType(const std::string& name)
{
    if (name == "string")
        return builtins->stringType;
    if (name == "number")
        return builtins->numberType;
    if (name == "boolean")
        return builtins->booleanType;
    if (name.size() > 1 && name.back() == '?')
        return arena.addType(Luau::UnionType{{valueType(name.substr(0, name.size() - 1)), builtins->nilType}});
    if (name.size() > 2 && name.front() == '{' && name.back() == '}')
    {
        Luau::TableType array;
        array.state = Luau::TableState::Sealed;
        array.indexer = Luau::TableIndexer{builtins->numberType, valueType(name.substr(1, name.size() - 2))};
        return arena.addType(std::move(array));
    }
    if (const auto type = environment->lookupType(name); type && type->typeParams.empty())
        return type->type;
    return builtins->anyType;
}
Luau::TypeId SchemaTypes::combinedTable(const std::set<std::string>& names)
{
    std::string key;
    for (const auto& name : names)
        key += std::to_string(name.size()) + ":" + name;
    if (const auto cached = tables.find(key); cached != tables.end())
        return cached->second;
    const auto eventBase = environment->lookupType("EventTable");
    const auto columnBase = environment->lookupType("EventColumn");
    if (!eventBase || !columnBase)
        return builtins->anyType;
    const auto eventClass = Luau::get<Luau::ExternType>(Luau::follow(eventBase->type));
    const auto columnClass = Luau::get<Luau::ExternType>(Luau::follow(columnBase->type));
    if (!eventClass || !columnClass)
        return eventBase->type;
    auto table = *eventClass;
    table.parent = eventBase->type;
    table.props.clear();
    auto metadata = std::make_shared<SchemaTypeMetadata>();
    metadata->project = project;
    metadata->names = names;
    metadata->resolution = names.size() == 1 ? "named event-table schema" : "combined event-table schemas";
    table.userData = metadata;
    std::map<std::string, std::vector<Luau::TypeId>> values;
    std::map<std::string, size_t> present;
    for (const auto& name : names)
    {
        std::set<std::string> fields;
        for (const auto& observation : eventSchemaFields(*project, {name}))
        {
            auto value = valueType(observation.field.type);
            auto& types = values[observation.field.name];
            if (std::find(types.begin(), types.end(), value) == types.end())
                types.push_back(value);
            fields.insert(observation.field.name);
        }
        for (const auto& field : fields)
            ++present[field];
    }
    const auto unionOf = [&](const std::vector<Luau::TypeId>& choices) -> Luau::TypeId
    {
        if (choices.empty())
            return builtins->neverType;
        return choices.size() == 1 ? choices.front() : arena.addType(Luau::UnionType{choices});
    };
    const auto makeColumn = [&](Luau::TypeId value, const std::string& field)
    {
        auto column = *columnClass;
        column.parent = columnBase->type;
        column.props.clear();
        auto fieldMetadata = std::make_shared<SchemaTypeMetadata>(*metadata);
        fieldMetadata->field = field;
        if (field.empty())
            fieldMetadata->resolution = "dynamic event-table column";
        column.userData = fieldMetadata;
        column.indexer = Luau::TableIndexer{builtins->numberType, value};
        const auto type = arena.addType(std::move(column));
        Luau::asMutable(type)->documentationSymbol = Luau::follow(columnBase->type)->documentationSymbol;
        return type;
    };
    std::vector<Luau::TypeId> columnNames;
    std::vector<Luau::TypeId> columnValues;
    bool optionalColumn = false;
    for (const auto& entry : values)
    {
        auto type = makeColumn(unionOf(entry.second), entry.first);
        if (present.at(entry.first) < names.size())
        {
            type = arena.addType(Luau::UnionType{{type, builtins->nilType}});
            optionalColumn = true;
        }
        table.props[entry.first] = Luau::Property::readonly(type);
        columnNames.push_back(arena.addType(Luau::SingletonType{Luau::StringSingleton{entry.first}}));
        for (auto value : entry.second)
            if (std::find(columnValues.begin(), columnValues.end(), value) == columnValues.end())
                columnValues.push_back(value);
    }
    if (hasCompleteEventSchema(*project, names))
    {
        auto fallback = makeColumn(unionOf(columnValues), "");
        if (optionalColumn)
            fallback = arena.addType(Luau::UnionType{{fallback, builtins->nilType}});
        table.indexer = Luau::TableIndexer{unionOf(columnNames), fallback};
    }
    else
        metadata->resolution += "; column list is not proven complete; open fallback retained";

    const auto signal = environment->lookupType("Signal");
    if (signal && signal->typeParams.size() == 1 && signal->typePackParams.empty())
        if (const auto payload = orderedEventPayload(*project, names))
        {
            const auto specializeSignal = [&](const char* member, bool includePlayer)
            {
                if (!Luau::lookupExternTypeProp(eventClass, member))
                    return;
                std::vector<Luau::TypeId> parameters;
                Luau::FunctionType callback{builtins->emptyTypePack, builtins->emptyTypePack};
                if (includePlayer)
                {
                    parameters.push_back(valueType("Instance"));
                    callback.argNames.emplace_back(Luau::FunctionArgument{"player", {}});
                }
                for (const auto& field : *payload)
                {
                    parameters.push_back(valueType(field.second));
                    if (Luau::isIdentifier(field.first) && !Luau::Lexer::isReserved(field.first))
                        callback.argNames.emplace_back(Luau::FunctionArgument{field.first, {}});
                    else
                        callback.argNames.emplace_back(std::nullopt);
                }
                callback.argTypes = arena.addTypePack(std::move(parameters));
                const auto callbackType = arena.addType(std::move(callback));
                Luau::ApplyTypeFunction instantiate{&arena};
                instantiate.typeArguments[signal->typeParams.front().ty] = callbackType;
                if (const auto specialized = instantiate.substitute(signal->type))
                {
                    const auto type = Luau::follow(*specialized);
                    if (type->owningArena == &arena)
                        if (auto alias = Luau::getMutable<Luau::TableType>(type))
                            alias->instantiatedTypeParams = {callbackType};
                    auto signalMetadata = std::make_shared<SchemaTypeMetadata>(*metadata);
                    signalMetadata->resolution = std::string(member) + " payload from ordered event-table fields";
                    structuralMetadata[type] = std::move(signalMetadata);
                    table.props[member] = Luau::Property::readonly(*specialized);
                }
            };
            specializeSignal("OnServerEvent", true);
            specializeSignal("OnClientEvent", false);
        }

    auto result = arena.addType(std::move(table));
    Luau::asMutable(result)->documentationSymbol = Luau::follow(eventBase->type)->documentationSymbol;
    tables[key] = result;
    return result;
}
static std::optional<Luau::TypeId> instantiateComponentType(
    Luau::TypeArena& arena, const Luau::TypeFun& type, std::initializer_list<Luau::TypeId> arguments)
{
    if (type.typeParams.size() < arguments.size())
        return std::nullopt;
    Luau::ApplyTypeFunction instantiate{&arena};
    size_t i = 0;
    for (const auto argument : arguments)
        instantiate.typeArguments[type.typeParams[i++].ty] = argument;
    for (; i < type.typeParams.size(); ++i)
    {
        const auto& parameter = type.typeParams[i];
        if (!parameter.defaultValue)
            return std::nullopt;
        const auto argument = instantiate.substitute(*parameter.defaultValue);
        if (!argument)
            return std::nullopt;
        instantiate.typeArguments[parameter.ty] = *argument;
    }
    return instantiate.substitute(type.type);
}

static std::optional<Luau::TypeId> instantiateComponentSignal(
    Luau::TypeArena& arena, const Luau::TypeFun& signal, std::vector<Luau::TypeId> payload)
{
    if (!signal.typeParams.empty() || signal.typePackParams.size() != 1)
        return std::nullopt;
    Luau::ApplyTypeFunction instantiate{&arena};
    instantiate.typePackArguments[signal.typePackParams.front().tp] = arena.addTypePack(std::move(payload));
    return instantiate.substitute(signal.type);
}

Luau::TypeId SchemaTypes::componentNamespace(Luau::TypeId original, bool clientScript)
{
    if (const auto cached = componentNamespaces.find(clientScript); cached != componentNamespaces.end())
        return cached->second;
    const auto base = Luau::get<Luau::ExternType>(Luau::follow(original));
    const auto handle = environment->lookupType("Component");
    if (!base || !handle || handle->typeParams.empty())
        return original;
    auto extended = *base;
    const auto fieldType = [this](const SchemaField& field)
    {
        auto type = valueType(field.type);
        if (field.optional)
            type = arena.addType(Luau::UnionType{{type, builtins->nilType}});
        return type;
    };
    const auto fieldHandleType = [&](const SchemaField& field, bool singleton)
    {
        const auto type = fieldType(field);
        // Custom optional and numeric fields are rejected by Tween.Play. A custom Vector2 field takes a Vector3 target.
        if (!field.optional && field.type == "Vector2")
            if (const auto handle = environment->lookupType(singleton ? "TweenOptSingletonField" : "TweenOptComponentField"))
                if (const auto specialized = instantiateComponentType(arena, *handle, {type, valueType("Vector3")}))
                    return specialized;
        if (!field.optional && (field.type == "Vector3" || field.type == "Color" || field.type == "Rotation"))
            if (const auto handle = environment->lookupType(singleton ? "TweenSingletonField" : "TweenComponentField"))
                if (const auto specialized = instantiateComponentType(arena, *handle, {type}))
                    return specialized;
        const auto handle = environment->lookupType(singleton ? "SingletonField" : "ComponentField");
        return handle ? instantiateComponentType(arena, *handle, {type}) : std::nullopt;
    };
    for (const auto& [name, component] : visibleComponentSchemas(*project, clientScript))
    {
        if (extended.props.count(name))
            continue;
        Luau::TypeId value = builtins->anyType;
        if (component && component->form == ComponentSchema::Form::Tag)
            value = builtins->trueType;
        else if (component && component->form == ComponentSchema::Form::Value && component->value)
            value = fieldType(*component->value);
        else if (component && component->form == ComponentSchema::Form::Record)
        {
            Luau::TableType record;
            record.state = Luau::TableState::Sealed;
            for (const auto& field : component->fields)
                record.props.insert_or_assign(field.name, Luau::Property::rw(fieldType(field)));
            value = arena.addType(std::move(record));
        }

        auto specialized = instantiateComponentType(arena, *handle, {value});
        if (component && component->form == ComponentSchema::Form::Tag)
            if (const auto tag = environment->lookupType("TagComponent"))
                if (const auto signal = environment->lookupType("ComponentSignal"))
                    if (const auto emptySignal = instantiateComponentSignal(arena, *signal, {}))
                        if (const auto tagType = instantiateComponentType(arena, *tag, {*emptySignal}))
                            specialized = tagType;
        if (!specialized)
            continue;
        if (component)
            if (const auto table = Luau::get<Luau::TableType>(Luau::follow(*specialized)))
            {
                auto fields = *table;
                for (const auto& field : component->fields)
                    if (!fields.props.count(field.name))
                        if (const auto type = fieldHandleType(field, component->singleton))
                            fields.props.emplace(field.name, Luau::Property::readonly(*type));

                if (component->form == ComponentSchema::Form::Value && component->value)
                    if (const auto type = fieldHandleType(*component->value, component->singleton))
                        if (const auto scalar = Luau::get<Luau::TableType>(Luau::follow(*type)))
                            for (const auto* trait : {"_in", "_tween"})
                                if (const auto property = scalar->props.find(trait); property != scalar->props.end())
                                    fields.props.try_emplace(trait, property->second);

                if (const auto signal = environment->lookupType("DeclaredSignal"))
                    for (const auto& [signalName, arguments] : component->signals)
                    {
                        std::vector<Luau::TypeId> payload;
                        for (const auto& argument : arguments)
                            payload.push_back(fieldType(argument));
                        if (const auto type = instantiateComponentSignal(arena, *signal, std::move(payload)))
                            fields.props.try_emplace(signalName, Luau::Property::readonly(*type));
                    }
                if (fields.props.size() != table->props.size())
                    specialized = arena.addType(std::move(fields));
            }
        auto property = Luau::Property::readonly(*specialized);
        if (!component || !component->singleton)
            property.tags.push_back(kProjectComponent);
        extended.props.emplace(name, std::move(property));
    }
    auto result = extended.props.size() == base->props.size() ? original : arena.addType(std::move(extended));
    componentNamespaces.emplace(clientScript, result);
    return result;
}

Luau::TypeId SchemaTypes::specializeSpawn(
    Luau::TypeId original, Luau::TypeId components, const std::string& global, bool clientScript)
{
    const auto key = std::make_pair(global, clientScript);
    if (const auto cached = spawnGlobals.find(key); cached != spawnGlobals.end())
        return cached->second;
    const auto initAlias = environment->lookupType("SpawnInit");
    const auto init = initAlias ? Luau::getTableType(initAlias->type) : nullptr;
    const auto space = Luau::get<Luau::ExternType>(Luau::follow(components));
    if (!init || !space)
        return original;
    auto extended = *init;
    for (const auto& [name, component] : visibleComponentSchemas(*project, clientScript))
    {
        if (extended.props.count(name))
            continue;
        const auto property = space->props.find(name);
        if (property == space->props.end() ||
            std::find(property->second.tags.begin(), property->second.tags.end(), kProjectComponent) == property->second.tags.end())
            continue;
        const auto handle = property->second.readTy ? Luau::getTableType(*property->second.readTy) : nullptr;
        if (!handle)
            continue;
        const auto valueField = handle->props.find("_val");
        if (valueField == handle->props.end() || !valueField->second.readTy)
            continue;
        auto value = *valueField->second.readTy;
        if (component && component->form == ComponentSchema::Form::Tag)
            value = builtins->booleanType;
        else if (component && component->form == ComponentSchema::Form::Record)
            if (const auto record = Luau::getTableType(value))
            {
                auto fields = *record;
                for (auto& [_, field] : fields.props)
                    if (field.readTy)
                        field = Luau::Property::rw(arena.addType(Luau::UnionType{{*field.readTy, builtins->nilType}}));
                value = arena.addType(std::move(fields));
            }
        extended.props.emplace(name, Luau::Property::rw(arena.addType(Luau::UnionType{{value, builtins->nilType}})));
    }
    if (extended.props.size() == init->props.size())
        return original;
    const auto specializedInit = arena.addType(std::move(extended));
    const auto replaceSpawn = [&](const auto& visit, Luau::TypeId type) -> Luau::TypeId
    {
        type = Luau::follow(type);
        if (const auto intersection = Luau::get<Luau::IntersectionType>(type))
        {
            auto copy = *intersection;
            for (auto& part : copy.parts)
                part = visit(visit, part);
            return copy.parts == intersection->parts ? type : arena.addType(std::move(copy));
        }
        const auto table = Luau::get<Luau::TableType>(type);
        if (!table)
            return type;
        const auto spawn = table->props.find("Spawn");
        if (spawn == table->props.end() || !spawn->second.readTy)
            return type;

        const auto call = Luau::get<Luau::FunctionType>(Luau::follow(*spawn->second.readTy));
        if (!call)
            return type;
        auto [arguments, tail] = Luau::flatten(call->argTypes);
        Luau::ApplyTypeFunction substitute{&arena};
        substitute.typeArguments[Luau::follow(initAlias->type)] = specializedInit;
        bool changed = false;
        for (auto& argument : arguments)
            if (const auto replacement = substitute.substitute(argument); replacement && *replacement != argument)
            {
                argument = *replacement;
                changed = true;
            }
        if (!changed)
            return type;
        auto function = *call;
        function.argTypes = arena.addTypePack(std::move(arguments), tail);
        auto library = *table;
        auto method = arena.addType(std::move(function));
        Luau::asMutable(method)->documentationSymbol = Luau::follow(*spawn->second.readTy)->documentationSymbol;
        library.props["Spawn"].setType(method);
        return arena.addType(std::move(library));
    };
    auto result = replaceSpawn(replaceSpawn, original);
    spawnGlobals.emplace(key, result);
    return result;
}

void SchemaTypes::bind(const Luau::ScopePtr& scope, const std::string& script, bool clientScript, bool componentsEnabled, bool handlesEnabled, bool legacyEventTables)
{
    const auto specialize = [&](const char* name, Luau::TypeId type)
    {
        Luau::Binding binding{type};
        if (const auto original = scope->lookupEx(Luau::AstName(name)))
        {
            binding = *original->first;
            if (type != binding.typeId)
                Luau::asMutable(type)->documentationSymbol = Luau::follow(binding.typeId)->documentationSymbol;
            binding.typeId = type;
        }
        scope->bindings[Luau::AstName(name)] = std::move(binding);
    };
    if (handlesEnabled)
        if (const auto handles = scope->lookup(Luau::AstName("handles")); handles && Luau::getTableType(Luau::follow(*handles)))
            specialize("handles", handleTable(script));

    if (!legacyEventTables || !scope->lookupType("EventTable"))
    {
        if (const auto original = scope->lookup(Luau::AstName("Component")); componentsEnabled && original)
        {
            const auto components = componentNamespace(*original, clientScript);
            specialize("Component", components);
            if (components != *original)
                for (const char* global : {"World", "Prefabs"})
                    if (const auto library = scope->lookup(Luau::AstName(global)))
                        specialize(global, specializeSpawn(*library, components, global, clientScript));
        }
        return;
    }
    for (const auto& feature : exportedSchemaFeatures())
    {
        const auto parameter = arena.addType(Luau::GenericType{"Name", Luau::Polarity::Negative});
        const auto function = feature.family == "handle" ? &handleLookup : feature.helper == "EventTableKeys" ? &keyLookup : &lookup;
        scope->privateTypeBindings[internalAlias(feature.helper)] =
            Luau::TypeFun{{{parameter, std::nullopt}}, arena.addType(Luau::TypeFunctionInstanceType{*function, {parameter}})};
    }
    scope->privateTypeBindings["EventTableKeys"] = scope->privateTypeBindings.at(internalAlias("EventTableKeys"));
    const auto binding = scope->lookup(Luau::AstName("game"));
    if (!binding)
        return;
    const auto original = Luau::getTableType(Luau::follow(*binding));
    if (!original)
        return;
    auto game = *original;
    const auto property = game.props.find("EventTable");
    if (property == game.props.end() || !property->second.readTy)
        return;
    const auto intersection = Luau::get<Luau::IntersectionType>(Luau::follow(*property->second.readTy));
    if (!intersection)
        return;
    auto callable = *intersection;
    for (auto& part : callable.parts)
    {
        const auto originalFunction = Luau::get<Luau::FunctionType>(Luau::follow(part));
        if (!originalFunction)
            continue;
        auto function = *originalFunction;
        const auto name = arena.addType(Luau::GenericType{"Name", Luau::Polarity::Negative});
        function.generics.push_back(name);
        auto [parameters, tail] = Luau::flatten(function.argTypes);
        if (parameters.empty())
            continue;
        parameters[0] = arena.addType(Luau::IntersectionType{{name, builtins->stringType}});
        function.argTypes = arena.addTypePack(std::move(parameters), tail);
        function.retTypes = arena.addTypePack({arena.addType(Luau::TypeFunctionInstanceType{lookup, {name}})});
        const auto specialized = arena.addType(std::move(function));
        Luau::asMutable(specialized)->documentationSymbol = Luau::follow(part)->documentationSymbol;
        part = specialized;
    }
    const auto specialized = arena.addType(std::move(callable));
    Luau::asMutable(specialized)->documentationSymbol = Luau::follow(*property->second.readTy)->documentationSymbol;
    game.props["EventTable"].readTy = specialized;
    specialize("game", arena.addType(std::move(game)));
}
Luau::TypeId SchemaTypes::handleTable(const std::string& script)
{
    if (const auto found = handles.find(script); found != handles.end())
        return found->second;
    const auto handlesBinding = environment->lookup(Luau::AstName("handles"));
    const auto instance = environment->lookupType("Instance");
    const auto entity = environment->lookupType("Entity");
    if (handlesBinding && (instance || entity))
    {
        const auto originalHandles = Luau::getTableType(Luau::follow(*handlesBinding));
        if (originalHandles)
        {
            auto handles = *originalHandles;
            const bool modern = !instance;
            const auto fields = handleSchemaFields(*project, script, modern);
            if (fields.empty() && (modern || !project->fresh))
                return *handlesBinding;
            const auto target = modern ? arena.addType(Luau::UnionType{{entity->type, builtins->nilType}}) : instance->type;
            for (const auto& observation : fields)
                handles.props[observation.field.name] = Luau::Property::readonly(target);
            const auto type = arena.addType(std::move(handles));
            auto metadata = std::make_shared<SchemaTypeMetadata>();
            metadata->project = project;
            metadata->script = script;
            metadata->resolution = project->capturedHandles.count(script) ? "project capture" :
                                   fields.empty() ? "no observed handle names in the current context; generic read-only handles"
                                                  : "handle reads in scripts attached to the same instance";
            structuralMetadata[type] = std::move(metadata);
            this->handles[script] = type;
            return type;
        }
    }
    return handlesBinding ? *handlesBinding : builtins->anyType;
}
std::shared_ptr<const SchemaTypeMetadata> SchemaTypes::metadata(Luau::TypeId type)
{
    type = Luau::follow(type);
    if (const auto external = Luau::get<Luau::ExternType>(type))
        return std::dynamic_pointer_cast<SchemaTypeMetadata>(external->userData);
    if (const auto optional = Luau::get<Luau::UnionType>(type))
        for (auto part : optional->options)
            if (auto data = metadata(part))
                return data;
    return nullptr;
}
std::shared_ptr<const SchemaTypeMetadata> SchemaTypes::findMetadata(Luau::TypeId type) const
{
    if (auto result = metadata(type))
        return result;
    const auto found = structuralMetadata.find(Luau::follow(type));
    return found == structuralMetadata.end() ? nullptr : found->second;
}
std::string renderSchemaDebug(const SchemaTypeMetadata& metadata)
{
    const auto& project = *metadata.project;
    std::string result = "\n\n___\n\n**Debug information**\n\nProject: " + project.projectName + " [" + project.projectId +
                         "]  \nResolution: " + metadata.resolution + "\n";
    const auto observations = metadata.names.empty() ? handleSchemaFields(project, metadata.script) : eventSchemaFields(project, metadata.names);
    if (!metadata.script.empty())
        if (const auto attachments = project.attachments.find(metadata.script); attachments != project.attachments.end())
            for (const auto& instance : attachments->second)
                result += "\nAttachment: " + instance.path + " [node " + std::to_string(instance.nodeId) + "] [instance " +
                          std::to_string(instance.instanceId) + "]\n";
    size_t count = 0;
    for (const auto& observation : observations)
    {
        if (!metadata.field.empty() && observation.field.name != metadata.field)
            continue;
        if (++count > 6)
        {
            result += "\nAdditional declarations are available in context inspection.\n";
            break;
        }
        result += "\n" + fileLink(observation.script, observation.field.line + 1) + (observation.unsaved ? " [unsaved]" : " [saved]");
        std::string expression = observation.field.expression;
        // Source text cannot terminate the Markdown block containing it.
        size_t longest = 0, run = 0;
        for (char c : expression)
        {
            run = c == '`' ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        const std::string fence(std::max<size_t>(3, longest + 1), '`');
        result += "\n\n" + fence + "luau\n" + expression + "\n" + fence + "\n";
    }
    result += "\n**Context**\n\nWorld snapshot: " + timestamp(project.capturedAt) + (project.fresh ? "" : " [stale]") +
              "  \nScript index updated: " + timestamp(project.updatedAt) + "  \nType export: " + project.exportState;
    if (!project.inputSource.kind.empty())
        result += "  \nSource: " + (project.inputSource.kind == "save" ? std::string("saved project") : project.inputSource.kind) +
                  "  \nSource path: " + fileLink(project.inputSource.path) + "  \nSource written: " + timestamp(project.inputSource.modifiedAtUnixMs);
    if (project.exportState != "not configured")
        result += "  \nExport path: " + fileLink(project.exportPath);
    if (project.exportedAt)
        result += "  \nExport updated: " + timestamp(project.exportedAt) + " [saved index]";
    if (project.captureDetails.is_object())
    {
        const auto history = buildContextCaptureReport(project.captureDetails, std::string_view(metadata.script));
        result += "\n\n**" + history.label + "**\n";
        for (const auto& item : history.children)
        {
            if (item.tags.empty())
            {
                result += "\n**" + item.label + "**\n";
                for (const auto& field : item.fields)
                    result += "\n- " + field.name + ": " + field.value;
                continue;
            }
            result += "\n- " + item.label + " [" + item.tags.front() + "]";
            for (const auto& field : item.fields)
                result += " Â· " + field.name + ": " + field.value;
        }
    }
    return result;
}
} // namespace luduvo

bool isIndexedLuduvoComponentAccess(const Luau::TypeError& error, const Luau::Module& module)
{
    Luau::TypeId receiver = nullptr;
    std::string_view member;
    if (const auto unknown = Luau::get<Luau::UnknownProperty>(error))
    {
        receiver = unknown->table;
        member = unknown->key;
    }
    else if (const auto similar = Luau::get<Luau::UnknownPropButFoundLikeProp>(error))
    {
        receiver = similar->table;
        member = similar->key;
    }

    const auto entity = receiver ? Luau::get<Luau::ExternType>(Luau::follow(receiver)) : nullptr;
    if (!entity || entity->name != "Entity")
        return false;
    const auto component = module.getModuleScope()->lookup(Luau::AstName("Component"));
    const auto space = component ? Luau::get<Luau::ExternType>(Luau::follow(*component)) : nullptr;
    if (!space)
        return false;
    const auto property = space->props.find(std::string(member));
    return property != space->props.end() &&
           std::find(property->second.tags.begin(), property->second.tags.end(), kProjectComponent) != property->second.tags.end();
}
