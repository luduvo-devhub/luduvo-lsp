export type ParamSpec = {
	Name: string,
	Type: "number" | "integer" | "boolean" | "string" | "enum" | "Vector3" | "instance" | "instances",
	Label: string?,
	Hidden: boolean?,
	From: "Selection"?,
	Default: (number | boolean | string | vector)?,
	Labels: {string}?,
}

export type OperatorSpec = {
	Id: string,
	Label: string,
	Tooltip: string?,
	Icon: string?,
	Params: {ParamSpec}?,
	Prefab: string?,
	Poll: ((ctx: PluginContext) -> (boolean, ...string?))?,
	Prepare: ((ctx: PluginContext, params: {[string]: any}) -> (({[string]: any} | boolean)?, ...string?))?,
	Execute: (ctx: PluginContext, params: {[string]: any}, data: {[string]: any}?) -> (boolean, ...string?),
}

export type PluginHit = {
	Part: Entity,
	Face: "Right" | "Top" | "Back" | "Left" | "Bottom" | "Front",
	Position: vector,
	Normal: vector,
	LocalPosition: vector,
	LocalNormal: vector,
}

export type PluginEvent = {
	Kind: "move" | "press" | "release" | "wheel" | "key",
	Button: number,
	Key: string?,
	Shift: boolean,
	Ctrl: boolean,
	Alt: boolean,
	WheelSteps: number,
	RayOrigin: vector,
	RayDirection: vector,
	DeltaX: number,
	DeltaY: number,
	Hit: PluginHit?,
}

export type OverlayItem = {
	Kind: "box" | "faceGrid" | "line" | "label",
	Part: Entity,
	Min: vector?,
	Max: vector?,
	Fill: boolean?,
	Face: ("Right" | "Top" | "Back" | "Left" | "Bottom" | "Front")?,
	Step: number?,
	A: vector?,
	B: vector?,
	At: vector?,
	Text: string?,
	Color: vector?,
}

export type ToolSpec = {
	Id: string,
	Label: string,
	Tooltip: string?,
	Icon: string?,
	Operator: string,
	Keys: {string}?,
	Modal: (ctx: PluginContext, event: PluginEvent) -> ("running" | "confirm" | "cancel" | "exit", ...any),
}

export type RibbonSpec = {
	Group: string,
	Items: {string},
}

declare extern type PluginEdit with
	function Create(self, class: string, props: {[string]: any}?, parent: Entity?): Entity
	function Copy(self, inst: Entity, props: {[string]: any}?): Entity
	function Set(self, inst: Entity, name: string, value: any): ()
	function Reshape(self, part: Entity, size: vector, position: vector): ()
	function AddAccessory(self, character: Entity, assetId: string, sha256: string?): (Entity?, string?)
	function SetParent(self, inst: Entity, parent: Entity?): ()
	function Destroy(self, inst: Entity): ()
	function Select(self, list: {Entity}): ()
	function SetCamera(self, position: vector, yaw: number, pitch: number, distance: number?): ()
end

declare extern type PluginContext with
	Selection: {Entity}
	MoveIncrement: number
	RotateIncrement: number
	Camera: {Position: vector, Pivot: vector, Yaw: number, Pitch: number, Distance: number, Focused: boolean}
	Seats: {{Id: number, Name: string, Kind: "person" | "agent", Color: vector, You: boolean, Selection: {Entity}}}
	Snap: (value: number, increment: number, from: number, to: number) -> number
	Edit: PluginEdit?
end

declare extern type Plugin with
	function Operator(self, spec: OperatorSpec): ()
	function Tool(self, spec: ToolSpec): ()
	function Ribbon(self, spec: RibbonSpec): ()
end

declare plugin: Plugin
