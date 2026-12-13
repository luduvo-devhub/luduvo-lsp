#include "Platform/luduvo/context/LuduvoContextReport.hpp"
#include "Platform/luduvo/schema/LuduvoSchemaIndex.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <sstream>

namespace luduvo
{

using json = nlohmann::json;

std::string renderReportMarkdown(const ReportNode& root)
{
    std::string output;
    const auto render = [&](const auto& self, const ReportNode& node, size_t depth) -> void
    {
        output += std::string(std::min<size_t>(6, depth + 1), '#') + " " + node.label;
        for (const auto& tag : node.tags)
            output += " [" + tag + "]";
        output += "\n\n";
        for (const auto& field : node.fields)
        {
            if (field.language.empty())
                output += "- " + field.name + ": " + (field.unknown ? "unknown" : field.value) + "\n";
            else
            {
                size_t longest = 0, count = 0;
                for (char c : field.value)
                {
                    count = c == '`' ? count + 1 : 0;
                    longest = std::max(longest, count);
                }
                const std::string fence(std::max<size_t>(3, longest + 1), '`');
                output += "\n" + fence + field.language + "\n" + field.value + "\n" + fence + "\n\n";
            }
        }
        output += "\n";
        for (const auto& child : node.children)
            self(self, child, depth + 1);
    };
    render(render, root, 0);
    return output;
}

static void appendSourceFields(ReportNode& result, const WorldDumpSource& source)
{
    result.fields.push_back({"Source", source.kind == "save" ? "saved project" : source.kind, source.kind.empty()});
    result.fields.push_back({"Source path", source.path, source.path.empty()});
    result.fields.push_back({"Source written", formatContextTimestamp(source.modifiedAtUnixMs), !source.modifiedAtUnixMs});
}
static ReportNode snapshotReport(const json& value)
{
    ReportNode result{"World snapshot"};
    if (const auto fresh = value.find("fresh"); fresh != value.end() && fresh->is_boolean() && !fresh->get<bool>())
        result.tags.push_back("stale");
    const auto captured = value.value("capturedAtUnixMs", json(nullptr));
    const auto path = value.value("sourcePath", json(nullptr));
    const auto time = captured.is_number_integer() ? captured.get<int64_t>() : 0;
    result.fields = {
        {"Captured", formatContextTimestamp(time), !time}, {"Dump path", path.is_string() ? path.get<std::string>() : "", !path.is_string()}};
    result.fields.push_back({"Producer", value.value("producer", "unknown")});
    if (const auto format = value.find("sceneFormat"); format != value.end() && !format->is_null())
        result.fields.push_back({"Scene format", format->dump()});
    if (const auto level = value.find("scriptApiLevel"); level != value.end() && level->is_number_unsigned())
        result.fields.push_back({"Script API level", level->dump()});
    appendSourceFields(result, value.value("inputSource", json::object()).get<WorldDumpSource>());
    return result;
}

ReportNode buildContextCaptureReport(const json& captures, std::optional<std::string_view> script)
{
    ReportNode report{"Dump history"};
    const auto& latest = captures.at("latest");
    for (const char* producer : {"studio-lsp", "ldv-dump", "world.dump"})
    {
        ReportNode provider{producer};
        const auto& capture = latest.at(producer);
        if (capture.is_null())
            provider.tags.push_back("no capture");
        else
        {
            provider.tags.push_back(capture.at("state").get<std::string>());
            const auto& captured = capture.at("capturedAtUnixMs");
            const auto time = captured.is_null() ? 0 : captured.get<int64_t>();
            provider.fields.push_back({"Captured", formatContextTimestamp(time), !time});
            if (const auto level = capture.find("scriptApiLevel"); level != capture.end() && level->is_number_unsigned())
                provider.fields.push_back({"Script API level", level->dump()});
            std::string sections;
            for (const auto& section : capture.at("sections"))
            {
                if (!sections.empty())
                    sections += ", ";
                sections += section.get<std::string>();
            }
            provider.fields.push_back({"Contains", sections.empty() ? "none" : sections});
            if (!script)
            {
                const auto& path = capture.at("sourcePath");
                if (!path.is_null())
                    provider.fields.push_back({"Dump path", path.get<std::string>()});
                const auto input = capture.at("inputSource").get<WorldDumpSource>();
                if (!input.kind.empty())
                    appendSourceFields(provider, input);
                provider.fields.push_back({"Scripts with captured handles", std::to_string(capture.at("handleScripts").get<size_t>())});
            }
        }
        report.children.push_back(std::move(provider));
    }

    ReportNode sources{"Data sources"};
    const auto& fields = captures.at("fields");
    const std::pair<const char*, const char*> sections[] = {{"hierarchy", "Hierarchy"}, {"attachments", "Attachments"}, {"tags", "Tags"},
        {"attributes", "Attributes"}, {"components", "Components"}, {"prefabs", "Prefabs"}, {"singletons", "Singletons"}};
    for (const auto& [key, label] : sections)
    {
        const auto& source = fields.at(key);
        std::string provider = "unavailable";
        if (!source.is_null())
        {
            provider = source.get<std::string>();
            if (latest.at(provider).at("state") == "stale")
                provider += " [stale]";
        }
        sources.fields.push_back({label, std::move(provider)});
    }
    if (const auto overlay = fields.find("hierarchyOverlay"); overlay != fields.end())
        sources.fields.push_back({"Live hierarchy overlay", overlay->get<std::string>()});
    const auto& handles = captures.at("handlesByScript");
    if (script)
    {
        if (!script->empty())
            sources.fields.push_back({"Captured handles", handles.value(std::string(*script), "unavailable")});
    }
    else
    {
        ReportNode scripts{"Captured handles by script"};
        for (const auto& [path, source] : handles.items())
            scripts.fields.push_back({path, source.get<std::string>()});
        if (!scripts.fields.empty())
            sources.children.push_back(std::move(scripts));
    }
    report.children.push_back(std::move(sources));
    return report;
}

ReportNode buildProjectSchemaReport(const json& value)
{
    const auto project = value.get<ProjectSchemas>();
    ReportNode root{"Schemas"};
    root.section = "schemas";
    root.tags = {project.projectId};
    ReportNode summary{"Summary"};
    summary.fields = {{"Scripts", std::to_string(project.scripts.size())}, {"Event tables", std::to_string(eventSchemaNames(project).size())},
        {"View", "saved index with any explicitly marked editor overlays"}, {"Type export", project.exportState},
        {"Export path", project.exportPath}};
    summary.fields.push_back({"Script index updated", formatContextTimestamp(project.updatedAt), !project.updatedAt});
    summary.fields.push_back({"World captured", formatContextTimestamp(project.capturedAt), !project.capturedAt});
    summary.fields.push_back({"Export updated", formatContextTimestamp(project.exportedAt), !project.exportedAt});
    if (!project.exportError.empty())
        summary.fields.push_back({"Export error", project.exportError});
    appendSourceFields(summary, project.inputSource);
    root.children.push_back(std::move(summary));
    if (const auto captures = value.find("captures"); captures != value.end() && captures->is_object())
        root.children.push_back(buildContextCaptureReport(*captures));
    ReportNode scripts{"Scripts"};
    for (const auto& file : project.scripts)
    {
        ReportNode script{file.first};
        script.tags = {file.second.unsaved ? "unsaved" : "saved"};
        script.fields = {{"Fingerprint", file.second.fingerprint}, {"Event registrations", std::to_string(file.second.events.size())},
            {"Handle assignments", std::to_string(file.second.handles.size())}};
        for (const auto& warning : file.second.warnings)
            script.fields.push_back({"Parse warning", warning});
        scripts.children.push_back(std::move(script));
    }
    root.children.push_back(std::move(scripts));
    ReportNode events{"Event tables"};
    for (const auto& name : eventSchemaNames(project))
    {
        ReportNode event{name};
        std::set<std::string> directions;
        std::map<std::string, std::set<std::string>> alternatives;
        for (const auto& script : project.scripts)
            for (const auto& registration : script.second.events)
                if (registration.name == name)
                {
                    directions.insert(registration.direction);
                    event.fields.push_back({"Registration", script.first + ":" + std::to_string(registration.line + 1) + " [" +
                                                                registration.direction + "]" + (script.second.unsaved ? " [unsaved]" : " [saved]")});
                    for (const auto& field : registration.fields)
                        alternatives[field.name].insert(field.type);
                }
        if (directions.size() > 1)
            event.tags.push_back("conflicting directions");
        for (const auto& observation : eventSchemaFields(project, {name}))
        {
            ReportNode field{observation.field.name};
            field.tags = {observation.field.type, observation.unsaved ? "unsaved" : "saved"};
            if (alternatives[observation.field.name].size() > 1)
                field.tags.push_back("union");
            field.fields.push_back({"Declaration", observation.script + ":" + std::to_string(observation.field.line + 1)});
            field.fields.push_back({"Source", observation.field.expression, false, "luau"});
            event.children.push_back(std::move(field));
        }
        events.children.push_back(std::move(event));
    }
    root.children.push_back(std::move(events));
    ReportNode handles{"Handles"};
    for (const auto& attachment : project.attachments)
    {
        ReportNode script{attachment.first};
        for (const auto& instance : attachment.second)
        {
            ReportNode node{instance.path};
            node.tags = {"node " + std::to_string(instance.nodeId)};
            if (instance.instanceId)
                node.tags.push_back("instance " + std::to_string(instance.instanceId));
            script.children.push_back(std::move(node));
        }
        for (const auto& field : handleSchemaFields(project, attachment.first))
        {
            ReportNode member{field.field.name};
            member.tags = {field.field.type, field.unsaved ? "unsaved" : "saved"};
            member.fields = {
                {"Declaration", field.script + ":" + std::to_string(field.field.line + 1)}, {"Source", field.field.expression, false, "luau"}};
            script.children.push_back(std::move(member));
        }
        handles.children.push_back(std::move(script));
    }
    root.children.push_back(std::move(handles));
    return root;
}

static std::string displayValue(const json& value)
{
    if (value.is_string())
        return value.get<std::string>();
    if (value.is_boolean())
        return value.get<bool>() ? "yes" : "no";
    if (value.is_null())
        return "unknown";
    return value.dump();
}

static ReportField reportField(std::string name, const json& value)
{
    return {std::move(name), displayValue(value), value.is_null()};
}

static void renderNode(std::ostringstream& output, const ReportNode& node, const std::string& indentation, bool last, bool root)
{
    if (!root)
        output << indentation << (last ? u8"\u2514\u2500\u2500 " : u8"\u251c\u2500\u2500 ");
    output << node.label;
    for (const std::string& tag : node.tags)
        output << " [" << tag << ']';
    output << '\n';

    const std::string childIndentation = root ? std::string{} : indentation + (last ? "    " : "|   ");
    const size_t itemCount = node.fields.size() + node.children.size();
    size_t itemIndex = 0;
    for (const ReportField& field : node.fields)
    {
        const bool itemLast = ++itemIndex == itemCount;
        output << childIndentation << (itemLast ? u8"\u2514\u2500\u2500 " : u8"\u251c\u2500\u2500 ") << field.name << ": " << field.value << '\n';
    }
    for (const ReportNode& child : node.children)
        renderNode(output, child, childIndentation, ++itemIndex == itemCount, false);
}

std::string renderReportText(const ReportNode& root)
{
    std::ostringstream output;
    renderNode(output, root, {}, true, true);
    return output.str();
}

static std::string sectionSlug(std::string_view label)
{
    std::string result;
    bool separator = false;
    for (unsigned char character : label)
    {
        if (character == '(')
            break;
        if (std::isalnum(character))
        {
            if (separator && !result.empty())
                result.push_back('-');
            result.push_back(char(std::tolower(character)));
            separator = false;
        }
        else
            separator = true;
    }
    return result.empty() ? "section" : result;
}

static void assignReportSections(ReportNode& node, bool root = false)
{
    if (root)
        node.section.clear();

    std::map<std::string, size_t> duplicates;
    for (ReportNode& child : node.children)
    {
        std::string sectionName = sectionSlug(child.label);
        if (!child.section.empty())
        {
            const size_t separator = child.section.find_last_of('.');
            sectionName = child.section.substr(separator == std::string::npos ? 0 : separator + 1);
        }
        const std::string base = node.section.empty() ? sectionName : node.section + "." + sectionName;
        const size_t occurrence = ++duplicates[base];
        child.section = occurrence == 1 ? base : base + "-" + std::to_string(occurrence);
        assignReportSections(child);
    }
}

static json reportNodeJson(const ReportNode& node)
{
    json result = {{"section", node.section}, {"label", node.label}, {"tags", node.tags}, {"fields", json::object()}, {"children", json::array()}};
    for (const ReportField& field : node.fields)
        result["fields"][field.name] = field.unknown ? json(nullptr) : json(field.value);
    for (const ReportNode& child : node.children)
        result["children"].push_back(reportNodeJson(child));
    return result;
}

json reportToJson(const ReportNode& report)
{
    ReportNode root = report;
    assignReportSections(root, true);
    return reportNodeJson(root);
}

static void appendReportSections(const ReportNode& node, std::vector<std::pair<std::string, std::string>>& result)
{
    if (!node.section.empty())
        result.emplace_back(node.section, node.label);
    for (const ReportNode& child : node.children)
        appendReportSections(child, result);
}

std::vector<std::pair<std::string, std::string>> listReportSections(ReportNode root)
{
    assignReportSections(root, true);
    std::vector<std::pair<std::string, std::string>> result;
    appendReportSections(root, result);
    return result;
}

static std::optional<ReportNode> filterReportNode(const ReportNode& node, const std::set<std::string>& selected)
{
    if (selected.count(node.section))
        return node;
    ReportNode result = node;
    result.fields.clear();
    result.children.clear();
    for (const ReportNode& child : node.children)
        if (auto filtered = filterReportNode(child, selected))
            result.children.push_back(std::move(*filtered));
    if (result.children.empty())
        return std::nullopt;
    return result;
}

std::optional<ReportNode> selectReportSections(ReportNode root, const std::vector<std::string>& sections, std::string* error)
{
    assignReportSections(root, true);
    if (sections.empty())
        return root;

    const auto available = listReportSections(root);
    std::set<std::string> availableIds;
    for (const auto& [id, _] : available)
        availableIds.insert(id);
    for (const std::string& section : sections)
    {
        if (availableIds.count(section))
            continue;
        if (error)
            *error = "unknown report section '" + section + "'; use --list-sections to see valid section IDs";
        return std::nullopt;
    }
    return filterReportNode(root, std::set<std::string>(sections.begin(), sections.end()));
}

static ReportNode sceneDetailNode(std::string label, const json& value)
{
    ReportNode result{std::move(label)};
    for (const auto& [key, field] : value.items())
    {
        const std::string childLabel =
            value.is_array() && field.is_object() && field.contains("name") && field["name"].is_string() ? field["name"].get<std::string>() : key;
        if (field.is_structured())
            result.children.push_back(sceneDetailNode(childLabel, field));
        else
            result.fields.push_back({childLabel, displayValue(field)});
    }
    return result;
}

static void appendSceneSections(ReportNode& report, const json& value)
{
    for (const auto& [key, label] : {std::pair{"prefabs", "Held prefabs"}, {"singletons", "World settings"}})
        if (const auto field = value.find(key); field != value.end())
        {
            auto section = sceneDetailNode(label, *field);
            section.section = key;
            if (field->is_null())
                section.fields.push_back({"Availability", "Unavailable in this capture"});
            else if (field->empty())
                section.fields.push_back({"Entries", "None"});
            report.children.push_back(std::move(section));
        }
}

static ReportNode scriptAttachmentNode(const json& attachment)
{
    ReportNode result{attachment.value("name", "<unnamed>")};
    if (const auto type = attachment.find("type"); type != attachment.end() && type->is_string() && !type->get_ref<const std::string&>().empty())
        result.tags.push_back(type->get<std::string>());
    if (const auto nodeId = attachment.find("nodeId"); nodeId != attachment.end() && !nodeId->is_null())
        result.tags.push_back("node " + displayValue(*nodeId));
    if (const auto instanceId = attachment.find("instanceId"); instanceId != attachment.end() && !instanceId->is_null())
        result.fields.push_back({"Instance ID", displayValue(*instanceId)});
    if (const auto index = attachment.find("sceneIndex"); index != attachment.end())
        result.tags.push_back("scene index " + displayValue(*index));
    if (const auto scene = attachment.find("scene"); scene != attachment.end() && scene->is_object())
        result.children.push_back(sceneDetailNode("Scene data", *scene));
    if (const auto position = attachment.find("position"); position != attachment.end() && position->is_object())
        result.fields.push_back({"Position", displayValue(position->value("x", 0.0)) + ", " + displayValue(position->value("y", 0.0)) + ", " +
                                                 displayValue(position->value("z", 0.0))});
    if (const auto parent = attachment.find("parent"); parent != attachment.end() && parent->is_object())
    {
        ReportNode parentNode{"Parent: " + parent->value("name", "<unnamed>")};
        parentNode.tags.push_back(parent->value("type", "<unknown>"));
        if (const auto id = parent->find("nodeId"); id != parent->end() && !id->is_null())
            parentNode.tags.push_back("node " + displayValue(*id));
        result.children.push_back(std::move(parentNode));
    }
    if (const auto children = attachment.find("children"); children != attachment.end() && children->is_array())
    {
        ReportNode childList{"Children (" + std::to_string(children->size()) + ")"};
        for (const json& child : *children)
            childList.children.push_back(scriptAttachmentNode(child));
        result.children.push_back(std::move(childList));
    }
    if (const auto scripts = attachment.find("scripts"); scripts != attachment.end() && scripts->is_array())
    {
        ReportNode scriptList{"Scripts (" + std::to_string(scripts->size()) + ")"};
        for (const json& script : *scripts)
            scriptList.children.push_back({displayValue(script)});
        result.children.push_back(std::move(scriptList));
    }
    return result;
}

static ReportNode buildProjectReport(const json& inspection, bool promoteContextTags);

static ReportNode buildScriptInspectionReport(const json& inspection)
{
    ReportNode root{"Script: " + inspection.value("inputPath", "<unknown>")};
    ReportNode summary{"Summary"};
    summary.section = "summary";
    summary.fields.push_back({"Side", inspection.value("side", "unspecified")});
    summary.fields.push_back({"Matching projects", std::to_string(inspection.value("projectCount", size_t(0)))});
    root.children.push_back(std::move(summary));

    std::vector<json> projects;
    if (const auto values = inspection.find("projects"); values != inspection.end() && values->is_array())
        projects.assign(values->begin(), values->end());
    std::sort(projects.begin(), projects.end(),
        [](const json& left, const json& right)
        {
            const std::string leftName = left.value("name", "");
            const std::string rightName = right.value("name", "");
            if (leftName != rightName)
                return leftName < rightName;
            return left.value("directory", "") < right.value("directory", "");
        });

    ReportNode projectList{"Projects (" + std::to_string(projects.size()) + ")"};
    ReportNode attachments{"Attached instances (0)"};
    size_t attachmentCount = 0;
    for (const json& project : projects)
    {
        ReportNode projectNode{project.value("name", "<unnamed>")};
        if (project.value("selected", false))
            projectNode.tags.push_back("active in LSP");
        projectNode.tags.push_back(project.value("fresh", false) ? "fresh" : "stale");
        projectNode.fields.push_back({"Directory", project.value("directory", "")});
        if (project.contains("schemas"))
            projectNode.children.push_back(buildProjectSchemaReport(project.at("schemas")));
        if (project.contains("snapshot"))
            projectNode.children.push_back(snapshotReport(project.at("snapshot")));
        if (project.contains("captures"))
            projectNode.children.push_back(buildContextCaptureReport(project.at("captures"), std::string_view(inspection.value("inputPath", ""))));
        projectList.children.push_back(std::move(projectNode));

        const auto projectAttachments = project.find("attachments");
        if (projectAttachments == project.end() || !projectAttachments->is_array() || projectAttachments->empty())
            continue;
        ReportNode attachmentProject{project.value("name", "<unnamed>") + " (" + std::to_string(projectAttachments->size()) + ")"};
        for (const json& attachment : *projectAttachments)
            attachmentProject.children.push_back(scriptAttachmentNode(attachment));
        attachmentCount += projectAttachments->size();
        attachments.children.push_back(std::move(attachmentProject));
    }
    attachments.label = "Attached instances (" + std::to_string(attachmentCount) + ")";
    root.children.push_back(std::move(projectList));
    root.children.push_back(std::move(attachments));
    return root;
}

static ReportNode buildWorldDumpReport(const json& inspection)
{
    ReportNode root{"World dump: " + inspection.value("inputPath", "<unknown>")};
    if (const auto summary = inspection.find("summary"); summary != inspection.end() && summary->is_object())
    {
        ReportNode summaryNode{"Summary"};
        summaryNode.section = "summary";
        summaryNode.fields.push_back({"Tick", displayValue(summary->value("tick", json(nullptr)))});
        summaryNode.fields.push_back({"Command sequence", displayValue(summary->value("commandSequence", json(nullptr)))});
        summaryNode.fields.push_back({"Instances", displayValue(summary->value("instanceCount", 0))});
        summaryNode.fields.push_back({"Root instances", displayValue(summary->value("rootInstanceCount", 0))});
        summaryNode.fields.push_back({"Script attachments", displayValue(summary->value("scriptAttachmentCount", 0))});
        root.children.push_back(std::move(summaryNode));
    }
    if (inspection.contains("snapshot"))
        root.children.push_back(snapshotReport(inspection.at("snapshot")));
    if (const auto scene = inspection.find("scene"); scene != inspection.end() && scene->is_object())
    {
        appendSceneSections(root, *scene);
        const auto& entities = scene->at("entities");
        std::map<size_t, std::vector<const json*>> children;
        std::vector<const json*> roots;
        for (const json& instance : entities)
        {
            const auto& parent = instance.at("parent");
            if (parent.is_null())
                roots.push_back(&instance);
            else
                children[parent.get<size_t>()].push_back(&instance);
        }
        std::function<ReportNode(const json&)> buildInstance = [&](const json& instance)
        {
            const size_t index = instance.at("index").get<size_t>();
            ReportNode node{instance.value("name", "<unnamed>")};
            if (const auto studio = instance.find("studio"); studio != instance.end())
            {
                const auto type = studio->value("type", "");
                if (!type.empty())
                    node.tags.push_back(type);
                node.tags.push_back("node " + displayValue(studio->at("nodeId")));
                node.fields.push_back({"Shape", displayValue(studio->at("shape"))});
                node.fields.push_back({"Instance ID", displayValue(studio->at("instanceId"))});
            }
            else
                node.tags.push_back("scene index " + std::to_string(index));
            for (const auto& [key, value] : instance.items())
                if (key != "index" && key != "parent" && key != "name" && key != "studio")
                    node.children.push_back(sceneDetailNode(key, value));
            for (const json* child : children[index])
                node.children.push_back(buildInstance(*child));
            return node;
        };
        ReportNode hierarchy{"Instances (" + std::to_string(entities.size()) + ")"};
        hierarchy.section = "instances";
        for (const json* instance : roots)
            hierarchy.children.push_back(buildInstance(*instance));
        root.children.push_back(std::move(hierarchy));
    }
    if (const auto scripts = inspection.find("scripts"); scripts != inspection.end() && scripts->is_array())
    {
        ReportNode scriptList{"Scripts (" + std::to_string(scripts->size()) + ")"};
        scriptList.section = "scripts";
        for (const json& script : *scripts)
            scriptList.children.push_back({displayValue(script)});
        root.children.push_back(std::move(scriptList));
    }
    if (const auto projects = inspection.find("projects"); projects != inspection.end() && projects->is_array() && !projects->empty())
    {
        ReportNode projectList{"Associated projects (" + std::to_string(projects->size()) + ")"};
        projectList.section = "projects";
        for (const json& project : *projects)
        {
            ReportNode projectNode = buildProjectReport(project, true);
            projectNode.label = project.value("name", "<unnamed>");
            projectList.children.push_back(std::move(projectNode));
        }
        root.children.push_back(std::move(projectList));
    }
    return root;
}

static ReportNode buildProjectReport(const json& inspection, bool promoteContextTags = false)
{
    ReportNode root{"Project: " + inspection.value("name", "<unnamed>")};
    ReportNode summaryNode{"Summary"};
    summaryNode.section = "summary";
    summaryNode.fields.push_back(reportField("Directory", inspection.value("directory", json(nullptr))));
    summaryNode.fields.push_back(reportField("Project file", inspection.value("projectFile", json(nullptr))));
    if (const auto summary = inspection.find("summary"); summary != inspection.end() && summary->is_object())
    {
        summaryNode.fields.push_back(reportField("Assets", summary->value("assetCount", json(nullptr))));
        summaryNode.fields.push_back(reportField("Scripts", summary->value("scriptCount", json(nullptr))));
        summaryNode.fields.push_back(reportField("Missing scripts", summary->value("missingScriptCount", json(nullptr))));
    }
    root.children.push_back(std::move(summaryNode));
    ReportNode scripts{"Project scripts"};
    const auto addScripts = [&](const char* field, const char* label, const char* tag)
    {
        const auto values = inspection.find(field);
        if (values == inspection.end() || !values->is_array() || values->empty())
            return;
        ReportNode group{std::string(label) + " (" + std::to_string(values->size()) + ")"};
        for (const json& value : *values)
        {
            const std::string path = displayValue(value);
            ReportNode script{std::filesystem::u8path(path).filename().generic_u8string()};
            script.tags.push_back(tag);
            script.fields.push_back({"Path", path});
            group.children.push_back(std::move(script));
        }
        scripts.children.push_back(std::move(group));
    };
    addScripts("declaredScripts", "Declared", "project asset");
    addScripts("autorunScripts", "Autorun", "autorun");
    addScripts("missingScripts", "Missing", "missing");
    if (!scripts.children.empty())
        root.children.push_back(std::move(scripts));
    if (const auto context = inspection.find("capturedContext"); context != inspection.end() && context->is_object())
    {
        if (promoteContextTags)
        {
            root.tags.push_back(context->value("fresh", false) ? "fresh" : "stale");
        }
        ReportNode captured{"Captured context"};
        if (!promoteContextTags)
        {
            captured.tags.push_back(context->value("fresh", false) ? "fresh" : "stale");
        }
        captured.fields.push_back({"ID", context->value("id", "")});
        captured.fields.push_back({"Instances", std::to_string(context->value("instanceCount", size_t(0)))});
        captured.fields.push_back({"Script attachments", std::to_string(context->value("scriptAttachmentCount", size_t(0)))});
        if (!context->value("staleReason", "").empty())
            captured.fields.push_back({"Stale reason", context->value("staleReason", "")});
        if (context->contains("snapshot"))
            captured.children.push_back(snapshotReport(context->at("snapshot")));
        if (context->contains("captures"))
            captured.children.push_back(buildContextCaptureReport(context->at("captures")));
        appendSceneSections(captured, *context);
        if (const auto alternate = context->find("alternateSnapshot"); alternate != context->end())
        {
            auto previous = snapshotReport(*alternate);
            previous.label = "Previous capture";
            appendSceneSections(previous, *alternate);
            captured.children.push_back(std::move(previous));
        }
        root.children.push_back(std::move(captured));
    }
    if (const auto attachments = inspection.find("attachments"); attachments != inspection.end() && attachments->is_array() && !attachments->empty())
    {
        ReportNode attachmentList{"Attached instances (" + std::to_string(attachments->size()) + ")"};
        for (const json& attachment : *attachments)
            attachmentList.children.push_back(scriptAttachmentNode(attachment));
        root.children.push_back(std::move(attachmentList));
    }
    return root;
}

static ReportNode buildProjectMatchesReport(const json& inspection)
{
    const auto projects = inspection.find("projects");
    const size_t matchCount = projects != inspection.end() && projects->is_array() ? projects->size() : 0;
    ReportNode root{"Project matches: " + inspection.value("selector", "") + " (" + std::to_string(matchCount) + ")"};
    ReportNode summary{"Summary"};
    summary.section = "summary";
    summary.fields.push_back({"Matches", std::to_string(matchCount)});
    root.children.push_back(std::move(summary));
    if (projects == inspection.end() || !projects->is_array())
        return root;
    for (const json& project : *projects)
    {
        ReportNode child = buildProjectReport(project, true);
        child.label = project.value("name", "<unnamed>");
        root.children.push_back(std::move(child));
    }
    return root;
}

static ReportNode buildInstanceInspectionReport(const json& inspection)
{
    const auto matches = inspection.find("projects");
    const size_t projectCount = matches != inspection.end() && matches->is_array() ? matches->size() : 0;
    ReportNode root{"Instance matches (" + std::to_string(inspection.value("matchCount", 0)) + ")"};
    ReportNode summary{"Summary"};
    summary.section = "summary";
    summary.fields.push_back({"Matches", std::to_string(inspection.value("matchCount", 0))});
    summary.fields.push_back({"Projects", std::to_string(projectCount)});
    root.children.push_back(std::move(summary));
    if (projectCount == 0)
        return root;

    for (const json& project : *matches)
    {
        const auto instances = project.find("instances");
        const size_t count = instances != project.end() && instances->is_array() ? instances->size() : 0;
        ReportNode projectNode{project.value("name", "<unnamed>") + " (" + std::to_string(count) + ")"};
        if (instances != project.end() && instances->is_array())
            for (const json& instance : *instances)
                projectNode.children.push_back(scriptAttachmentNode(instance));
        root.children.push_back(std::move(projectNode));
    }
    return root;
}

static ReportNode buildContextOverviewReport(const json& inspection);

ReportNode buildContextInspectionReport(const json& inspection)
{
    const std::string kind = inspection.value("kind", "unknown");
    if (kind == "context")
        return buildContextOverviewReport(inspection);
    if (kind == "script")
        return buildScriptInspectionReport(inspection);
    if (kind == "worldDump")
        return buildWorldDumpReport(inspection);
    if (kind == "project")
    {
        auto report = buildProjectReport(inspection);
        if (inspection.contains("schemas"))
            report.children.push_back(buildProjectSchemaReport(inspection.at("schemas")));
        return report;
    }
    if (kind == "projects")
        return buildProjectMatchesReport(inspection);
    if (kind == "instance")
        return buildInstanceInspectionReport(inspection);
    return ReportNode{"Context inspection", {}, {{"Data", inspection.dump()}}};
}

static ReportNode candidateGroup(const std::string& label, const json& values)
{
    ReportNode group{label + " (" + std::to_string(values.is_array() ? values.size() : 0) + ")"};
    if (!values.is_array())
        return group;
    for (const json& value : values)
    {
        ReportNode item{value.value("label", value.value("id", "<unknown>"))};
        if (const std::string id = value.value("id", ""); !id.empty() && id != item.label)
            item.fields.push_back({"ID", id});
        if (const std::string path = value.value("path", ""); !path.empty())
            item.fields.push_back({"Path", path});
        group.children.push_back(std::move(item));
    }
    return group;
}

static ReportNode buildContextOverviewReport(const json& inspection)
{
    ReportNode root{"Project context"};
    ReportNode summary{"Summary"};
    summary.section = "summary";
    summary.fields.push_back({"State directory", inspection.value("stateDirectory", "")});
    if (const auto catalog = inspection.find("catalog"); catalog != inspection.end() && catalog->is_object())
    {
        summary.fields.push_back({"Projects", std::to_string(catalog->value("projects", json::object()).size())});
        const auto projects = catalog->find("projects");
        if (projects != catalog->end() && projects->is_object())
        {
            ReportNode projectList{"Projects (" + std::to_string(projects->size()) + ")"};
            for (const auto& entry : projects->items())
            {
                const auto& projectId = entry.key();
                const auto& project = entry.value();
                ReportNode item{project.value("name", projectId)};
                item.tags.push_back(project.value("fresh", false) ? "fresh" : "stale");
                item.fields.push_back({"ID", projectId});
                item.fields.push_back({"Directory", project.value("directory", "")});
                if (!project.value("staleReason", "").empty())
                    item.fields.push_back({"Stale reason", project.value("staleReason", "")});
                if (!project.value("dumpPath", "").empty())
                    item.fields.push_back({"World dump", project.value("dumpPath", "")});
                item.fields.push_back({"Instances", std::to_string(project.value("instanceCount", size_t(0)))});
                item.fields.push_back({"Script attachments", std::to_string(project.value("scriptAttachmentCount", size_t(0)))});

                const auto addScripts = [&](const char* field, const char* label)
                {
                    const json values = project.value(field, json::array());
                    if (!values.is_array() || values.empty())
                        return;
                    ReportNode group{std::string(label) + " (" + std::to_string(values.size()) + ")"};
                    for (const json& value : values)
                    {
                        const std::string path = displayValue(value);
                        ReportNode script{std::filesystem::u8path(path).filename().generic_u8string()};
                        script.fields.push_back({"Path", path});
                        group.children.push_back(std::move(script));
                    }
                    item.children.push_back(std::move(group));
                };
                addScripts("declaredScripts", "Declared scripts");
                addScripts("autorunScripts", "Autorun scripts");
                addScripts("worldScripts", "World scripts");
                addScripts("attachedScripts", "Inferred scripts");
                const auto details = inspection.find("projectDetails");
                if (details != inspection.end() && details->is_object() && details->contains(projectId) && details->at(projectId).is_object())
                {
                    const auto& detail = details->at(projectId);
                    if (detail.contains("snapshot"))
                        item.children.push_back(snapshotReport(detail.at("snapshot")));
                    if (detail.contains("captures"))
                        item.children.push_back(buildContextCaptureReport(detail.at("captures")));
                    if (detail.contains("schemas"))
                        item.children.push_back(buildProjectSchemaReport(detail.at("schemas")));
                }
                projectList.children.push_back(std::move(item));
            }
            root.children.push_back(std::move(projectList));
        }
    }
    root.children.insert(root.children.begin(), std::move(summary));
    if (const auto cleanup = inspection.find("cleanup"); cleanup != inspection.end() && cleanup->is_object())
    {
        size_t total = 0;
        for (const auto& [_, values] : cleanup->items())
            if (values.is_array())
                total += values.size();
        ReportNode candidates{"Cleanup candidates (" + std::to_string(total) + ")"};
        candidates.children.push_back(candidateGroup("Dead clients", cleanup->value("clients", json::array())));
        candidates.children.push_back(candidateGroup("Missing projects", cleanup->value("projects", json::array())));
        candidates.children.push_back(candidateGroup("Orphaned snapshots", cleanup->value("snapshots", json::array())));
        root.children.push_back(std::move(candidates));
    }
    return root;
}

ReportNode buildContextStatusReport(const json& status)
{
    ReportNode root{"Luduvo context helper"};
    root.tags.push_back(status.value("running", false) ? "running" : "stopped");
    root.fields.push_back({"State directory", status.value("stateDirectory", "")});
    root.fields.push_back({"Catalog", status.value("catalogPath", "")});
    root.fields.push_back({"Catalog generation", std::to_string(status.value("catalogGeneration", uint64_t(0)))});
    root.fields.push_back({"Known projects", std::to_string(status.value("projectCount", size_t(0)))});
    if (const auto configuration = status.find("configuration"); configuration != status.end() && configuration->is_object())
    {
        ReportNode settings{"Configuration"};
        settings.fields.push_back({"Enabled", configuration->value("enabled", false) ? "yes" : "no"});
        settings.fields.push_back({"Automatic dumps", configuration->value("autoDump", true) ? "enabled" : "disabled"});
        settings.fields.push_back({"Dump method", configuration->value("dumpMethod", "auto")});
        settings.fields.push_back({"Lazy refresh", configuration->value("lazyRefresh", false) ? "enabled" : "disabled"});
        root.children.push_back(std::move(settings));
    }
    if (status.value("running", false))
        root.fields.push_back({"Helper process", "PID " + std::to_string(status.value("helperProcessId", uint64_t(0)))});
    else
        root.fields.push_back({"Helper process", "none"});

    const json clients = status.value("clients", json::array());
    ReportNode clientList{"LSP clients (" + std::to_string(clients.is_array() ? clients.size() : 0) + ")"};
    if (clients.is_array())
        for (const json& client : clients)
        {
            ReportNode clientNode{"PID " + std::to_string(client.value("processId", uint64_t(0)))};
            clientNode.tags.push_back(client.value("live", false) ? "live" : "dead");
            const json projects = client.value("projects", json::array());
            ReportNode projectList{"Projects (" + std::to_string(projects.is_array() ? projects.size() : 0) + ")"};
            if (projects.is_array())
                for (const json& project : projects)
                {
                    ReportNode projectNode{project.value("name", project.value("id", "<unknown>"))};
                    projectNode.fields.push_back({"ID", project.value("id", "")});
                    if (!project.value("directory", "").empty())
                        projectNode.fields.push_back({"Directory", project.value("directory", "")});
                    projectList.children.push_back(std::move(projectNode));
                }
            clientNode.children.push_back(std::move(projectList));
            clientList.children.push_back(std::move(clientNode));
        }
    root.children.push_back(std::move(clientList));

    const size_t deadClients = status.value("deadClientCount", size_t(0));
    const size_t missingProjects = status.value("missingProjectCount", size_t(0));
    const size_t orphanedSnapshots = status.value("orphanedSnapshotCount", size_t(0));
    ReportNode cleanup{"Cleanup candidates (" + std::to_string(deadClients + missingProjects + orphanedSnapshots) + ")"};
    cleanup.fields.push_back({"Dead clients", std::to_string(deadClients)});
    cleanup.fields.push_back({"Missing projects", std::to_string(missingProjects)});
    cleanup.fields.push_back({"Orphaned snapshots", std::to_string(orphanedSnapshots)});
    root.children.push_back(std::move(cleanup));
    return root;
}

} // namespace luduvo
