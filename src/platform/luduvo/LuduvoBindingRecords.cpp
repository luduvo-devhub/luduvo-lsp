#include "Platform/luduvo/LuduvoBindingRecords.hpp"

const std::vector<LuduvoBuiltinResourceBinding> luduvoBuiltinResourceBindings = {
    {"game.EventTable", "name", "event-table"},
    {"Instance.new", "name", "object"},
    {"PluginEdit.Create", "class", "object"},
    {"Instance.AddComponent", "name", "component", true, true},
    {"Instance.FindAncestorWithComponent", "name", "component"},
    {"Instance.FindFirstChild", "name", "children"},
    {"Instance.WaitForChild", "name", "children"},
    {"Instance.GetAttributeChangedSignal", "name", "attribute"},
    {"Instance.HasComponent", "name", "component"},
    {"Instance.RemoveComponent", "name", "component", true, true},
    {"Query.With", "name", "component"},
    {"Query.Without", "name", "component"},
    {"game.Prefabs.Exists", "name", "prefab"},
    {"game.Prefabs.Id", "name", "prefab"},
    {"game.Prefabs.RevertAddedComponent", "name", "component"},
    {"game.Prefabs.Spawn", "prefab", "prefab"},
    {"game.World.Each", "component", "component"},
    {"game.World.HasComponent", "component", "component"},
    {"game.World.Query", "components", "component", true, true},
    {"game.World.Spawn", "components", "component", true, true},
    {"game.Tags.Find", "tag", "tag"},
    {"game.Tags.Add", "tag", "tag"},
    {"game.Tags.Remove", "tag", "tag"},
    {"game.Tags.GetInstanceAddedSignal", "tag", "tag"},
    {"game.Tags.GetInstanceRemovedSignal", "tag", "tag"},
    {"game.Tags.Has", "tag", "tag"},
    {"World.Each", "component", "component"},
    {"World.HasComponent", "component", "component"},
    {"World.Query", "components", "component", true, true},
    {"World.Spawn", "components", "component", true, true},
    {"World.FindFirstChild", "name", "children"},
    {"World.WaitForChild", "name", "children"},
};

const std::vector<LuduvoBuiltinFieldBinding> luduvoBuiltinFieldBindings = {
    {"handles", "member", "handle"},
    {"Instance", "member", "children"},
    {"Instance.attr", "member", "attribute"},
    {"World", "member", "children"},
    {"EventTableFor", "typeArgument", "event-table"},
    {"EventTableKeys", "typeArgument", "event-table"},
    {"HandlesFor", "typeArgument", "script"},
};

const std::vector<LuduvoColorBinding> luduvoBuiltinColorBindings = {
    {"Color3.new", {"r", "g", "b"}, ColorPresentationEncoding::Rgb},
    {"Color3.fromRGB", {"r", "g", "b"}, ColorPresentationEncoding::Rgb255},
    {"Color3.fromHSV", {"hue", "saturation", "value"}, ColorPresentationEncoding::Hsv},
    {"Color3.fromHex", {"hex"}, ColorPresentationEncoding::Hex},
};
