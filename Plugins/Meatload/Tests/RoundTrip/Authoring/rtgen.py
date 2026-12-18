"""Small DSL that writes JSON specs for the BPRoundTripAuthor commandlet.

A spec file lists assets in dependency order. Graph bodies are an ordered list of ops
(node / link / set), applied in that order so wildcard pins get their types from links
before defaults land, and class pins (SpawnActor, CreateWidget) rebuild their pins before
anything links to them.
"""
import json
import os

ROOT = "/Game/Mods/BPRoundTrip"
SUPPORT = ROOT + "/Support"
ACTOR = "/Script/Engine.Actor"

LIBS = {
    "KismetSystemLibrary": "/Script/Engine.KismetSystemLibrary",
    "KismetMathLibrary": "/Script/Engine.KismetMathLibrary",
    "KismetStringLibrary": "/Script/Engine.KismetStringLibrary",
    "KismetTextLibrary": "/Script/Engine.KismetTextLibrary",
    "KismetArrayLibrary": "/Script/Engine.KismetArrayLibrary",
    "BlueprintMapLibrary": "/Script/Engine.BlueprintMapLibrary",
    "BlueprintSetLibrary": "/Script/Engine.BlueprintSetLibrary",
    "GameplayStatics": "/Script/Engine.GameplayStatics",
    "Actor": "/Script/Engine.Actor",
    "Pawn": "/Script/Engine.Pawn",
    "SceneComponent": "/Script/Engine.SceneComponent",
    "PrimitiveComponent": "/Script/Engine.PrimitiveComponent",
    "ActorComponent": "/Script/Engine.ActorComponent",
    "StaticMeshComponent": "/Script/Engine.StaticMeshComponent",
    "UserWidget": "/Script/UMG.UserWidget",
    "WidgetBlueprintLibrary": "/Script/UMG.WidgetBlueprintLibrary",
}


def lit(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, float):
        return repr(value)
    return str(value)


def gen_class(path):
    """Blueprint asset path -> its generated class path."""
    name = path.rsplit("/", 1)[1]
    return f"{path}.{name}_C"


def asset_obj(path):
    name = path.rsplit("/", 1)[1]
    return f"{path}.{name}"


def member_ref(func):
    """'Lib.Func', 'self.Func' or '<class path>:Func' -> FMemberReference text."""
    if func.startswith("self."):
        return f'(MemberName="{func[5:]}",bSelfContext=True)'
    if ":" in func and func.startswith("/"):
        owner, name = func.rsplit(":", 1)
    else:
        lib, name = func.split(".", 1)
        owner = LIBS[lib]
    return f'(MemberParent="{owner}",MemberName="{name}")'


class Pin:
    def __init__(self, node, name):
        self.node, self.name = node, name


class Node:
    def __init__(self, graph, nid):
        self.graph, self.id = graph, nid

    def __getitem__(self, pin):
        return Pin(self, pin)

    # The node's first visible data output
    @property
    def out(self):
        return self["$out"]


class Graph:
    def __init__(self, name):
        self.name = name
        self.ops = []
        self.count = 0
        self.entry = Node(self, "entry")
        self.result = Node(self, "result")

    def _id(self, hint):
        self.count += 1
        return f"{hint}{self.count}"

    def node(self, cls, props=None, pins=None, **extra):
        nid = self._id(cls.split(".")[-1].replace("K2Node_", "").lower()[:10])
        index = self.count - 1
        op = {"op": "node", "id": nid, "class": cls, "props": props or {},
              "pos": [320 * (index % 8), 260 * (index // 8)]}
        op.update(extra)
        self.ops.append(op)
        node = Node(self, nid)
        self.pins(node, pins)
        return node

    def pins(self, node, pins):
        """Link Pin values, set literal defaults for everything else."""
        for name, value in (pins or {}).items():
            name = "self" if name == "target" else name
            if isinstance(value, Pin):
                self.link(value, node[name])
            elif isinstance(value, Node):
                self.link(value.out, node[name])
            elif value is not None:
                self.set(node[name], value)
        return node

    def link(self, src, dst):
        if isinstance(src, Node):
            src = src.out
        self.ops.append({"op": "link", "a": src.node.id, "ap": src.name, "b": dst.node.id, "bp": dst.name})

    def set(self, pin, value):
        self.ops.append({"op": "set", "a": pin.node.id, "ap": pin.name, "value": lit(value)})

    def chain(self, *items):
        """Exec wiring: Nodes use then/execute, Pins name the exec pin explicitly."""
        for a, b in zip(items, items[1:]):
            src = a if isinstance(a, Pin) else a["then"]
            dst = b if isinstance(b, Pin) else b["execute"]
            self.link(src, dst)
        return items[-1]

    # ---- common nodes

    def event(self, name, owner=ACTOR):
        return self.node("K2Node_Event", {"EventReference": f'(MemberParent="{owner}",MemberName="{name}")',
                                          "bOverrideFunction": "True"})

    def custom_event(self, name, params=()):
        return self.node("K2Node_CustomEvent", {"CustomFunctionName": name},
                         userPins=[{"name": n, "type": t} for n, t in params])

    def call(self, func, **pins):
        cls = "K2Node_CallArrayFunction" if func.startswith("KismetArrayLibrary.") else "K2Node_CallFunction"
        return self.node(cls, {"FunctionReference": member_ref(func)}, pins)

    def message(self, iface_class, func, **pins):
        return self.node("K2Node_Message", {"FunctionReference": f'(MemberParent="{iface_class}",MemberName="{func}")'}, pins)

    def print(self, text, **pins):
        return self.call("KismetSystemLibrary.PrintString", InString=text, **pins)

    def get(self, var, local=False):
        if local:
            return _VarNode(self.node("K2Node_VariableGet", localVar=var), var)
        return _VarNode(self.node("K2Node_VariableGet", {"VariableReference": f'(MemberName="{var}",bSelfContext=True)'}), var)

    def set_var(self, var, value=None, local=False):
        if local:
            node = self.node("K2Node_VariableSet", localVar=var)
        else:
            node = self.node("K2Node_VariableSet", {"VariableReference": f'(MemberName="{var}",bSelfContext=True)'})
        return self.pins(node, {var: value})

    def branch(self, cond):
        return self.pins(self.node("K2Node_IfThenElse"), {"Condition": cond})

    def seq(self, outputs=2):
        return self.node("K2Node_ExecutionSequence", addpins=outputs - 2)

    def macro(self, name, lib="StandardMacros", **pins):
        lib_path = {"StandardMacros": "/Engine/EditorBlueprintResources/StandardMacros",
                    "ActorMacros": "/Engine/EditorBlueprintResources/ActorMacros"}[lib]
        ref = f'(MacroGraph="{lib_path}.{lib}:{name}",GraphBlueprint="{lib_path}.{lib}")'
        return self.node("K2Node_MacroInstance", {"MacroGraphReference": ref}, pins)

    def cast(self, target_class, obj, pure=False):
        node = self.node("K2Node_DynamicCast", {"TargetType": target_class}, pureCast=pure)
        return self.pins(node, {"Object": obj})

    def make_struct(self, struct, **pins):
        return self.node("K2Node_MakeStruct", {"StructType": struct}, pins)

    def break_struct(self, struct, value):
        return self.pins(self.node("K2Node_BreakStruct", {"StructType": struct}), {self._struct_pin(struct): value})

    @staticmethod
    def _struct_pin(struct):
        return struct.rsplit(".", 1)[-1]

    def make_array(self, items):
        node = self.node("K2Node_MakeArray", addpins=max(0, len(items) - 1))
        return self.pins(node, {f"[{i}]": v for i, v in enumerate(items)})

    def call_parent(self, func, owner, **pins):
        """Parent: <func> call node, owner is the class that declares or last overrides the function."""
        return self.node("K2Node_CallParentFunction", {"FunctionReference": f'(MemberParent="{owner}",MemberName="{func}")'}, pins)

    def self_node(self):
        return self.node("K2Node_Self")

    def spawn(self, cls, transform, **pins):
        node = self.node("K2Node_SpawnActorFromClass")
        self.set(node["Class"], cls)
        return self.pins(node, dict(SpawnTransform=transform, **pins))

    def create_widget(self, cls, **pins):
        node = self.node("K2Node_CreateWidget")
        self.set(node["Class"], cls)
        return self.pins(node, pins)

    def format_text(self, fmt, **args):
        node = self.node("K2Node_FormatText")
        self.set(node["Format"], fmt)
        return self.pins(node, args)

    def switch_int(self, cases, selection, start=0):
        node = self.node("K2Node_SwitchInteger", {"StartIndex": str(start)}, addpins=cases)
        return self.pins(node, {"Selection": selection})

    def switch_string(self, names, selection):
        names_text = "(" + ",".join(f'"{n}"' for n in names) + ")"
        node = self.node("K2Node_SwitchString", {"PinNames": names_text})
        return self.pins(node, {"Selection": selection})

    def switch_name(self, names, selection):
        names_text = "(" + ",".join(f'"{n}"' for n in names) + ")"
        node = self.node("K2Node_SwitchName", {"PinNames": names_text})
        return self.pins(node, {"Selection": selection})

    def switch_enum(self, enum, selection):
        node = self.node("K2Node_SwitchEnum", enum=enum)
        return self.pins(node, {"Selection": selection})

    def select(self, options, index):
        node = self.node("K2Node_Select", addpins=max(0, len(options) - 2))
        self.pins(node, {"Index": index})
        return self.pins(node, {f"Option {i}": v for i, v in enumerate(options)})

    def timeline(self, name):
        return self.node("K2Node_Timeline", {"TimelineName": name})

    def add_delegate(self, dispatcher, event=None):
        node = self.node("K2Node_AddDelegate", {"DelegateReference": f'(MemberName="{dispatcher}",bSelfContext=True)'})
        if event is not None:
            self.link(event["OutputDelegate"], node["Delegate"])
        return node

    def call_delegate(self, dispatcher, **pins):
        node = self.node("K2Node_CallDelegate", {"DelegateReference": f'(MemberName="{dispatcher}",bSelfContext=True)'})
        return self.pins(node, pins)

    def create_delegate(self, func_name, obj=None):
        node = self.node("K2Node_CreateDelegate", {"SelectedFunctionName": func_name})
        if obj is not None:
            self.link(obj if isinstance(obj, Pin) else obj["self"], node["self"])
        return node

    def class_defaults(self, cls):
        node = self.node("K2Node_GetClassDefaults")
        self.set(node["Class"], cls)
        return node

    def bound_event(self, component, delegate):
        return self.node("K2Node_ComponentBoundEvent", bound={"component": component, "delegate": delegate})

    def enum_literal(self, enum, value):
        node = self.node("K2Node_EnumLiteral", {"Enum": enum})
        self.set(node["Enum"], value)
        return node


class _VarNode(Node):
    """Variable get node whose main output is the variable pin."""

    def __init__(self, node, var):
        super().__init__(node.graph, node.id)
        self.var = var

    @property
    def out(self):
        return self[self.var]


class Asset:
    def spec(self):
        raise NotImplementedError


class Enum(Asset):
    def __init__(self, name, values, folder=SUPPORT):
        self.path = f"{folder}/{name}"
        self.values = values

    @property
    def obj(self):
        return asset_obj(self.path)

    def value(self, display):
        return f"NewEnumerator{self.values.index(display)}"

    def spec(self):
        return {"kind": "enum", "path": self.path, "values": self.values}


class Struct(Asset):
    def __init__(self, name, fields, folder=SUPPORT):
        self.path = f"{folder}/{name}"
        self.fields = fields

    @property
    def obj(self):
        return asset_obj(self.path)

    def spec(self):
        return {"kind": "struct", "path": self.path,
                "fields": [{"name": n, "type": t, **({"default": d} if d is not None else {})} for n, t, d in self.fields]}


class Blueprint(Asset):
    def __init__(self, name, parent=ACTOR, folder=ROOT, type="normal", factory=None, interfaces=()):
        self.path = f"{folder}/{name}"
        self.parent, self.type, self.factory = parent, type, factory
        self.interfaces = list(interfaces)
        self.variables, self.components, self.dispatchers, self.functions, self.timelines = [], [], [], [], []
        self.graphs = {}
        self.widgets = []
        self.inherited, self.default_values = [], {}

    @property
    def cls(self):
        return gen_class(self.path)

    def var(self, name, type, default=None, **flags):
        self.variables.append({"name": name, "type": type, **({"default": lit(default)} if default is not None else {}), **flags})
        return self

    def component(self, name, cls, parent=None, **props):
        """parent may name a component of this blueprint, of a parent blueprint, or a native component property."""
        self.components.append({"name": name, "class": cls, **({"parent": parent} if parent else {}),
                                **({"props": {k: lit(v) for k, v in props.items()}} if props else {})})
        return self

    def inherit(self, component, **props):
        """Override properties of a component inherited from a parent blueprint."""
        self.inherited.append({"component": component, "props": {k: lit(v) for k, v in props.items()}})
        return self

    def defaults(self, values):
        """Class default overrides: {"Var": value} or {"NativeComponent.Property": value}."""
        self.default_values.update({k: lit(v) for k, v in values.items()})
        return self

    def dispatcher(self, name, params=()):
        self.dispatchers.append({"name": name, "params": [{"name": n, "type": t} for n, t in params]})
        return self

    def override(self, name):
        """Function override of a parent class function; its signature comes from the parent."""
        self.functions.append({"name": name, "override": True})
        return self.graph(name)

    def function(self, name, inputs=(), outputs=(), pure=False, locals=(), const=False):
        self.functions.append({"name": name, "pure": pure, "const": const,
                               "inputs": [{"name": n, "type": t} for n, t in inputs],
                               "outputs": [{"name": n, "type": t} for n, t in outputs],
                               "locals": [{"name": n, "type": t, **({"default": lit(d)} if d is not None else {})}
                                          for n, t, d in (l if len(l) == 3 else (*l, None) for l in locals)]})
        return self.graph(name)

    def timeline(self, name, length=1.0, tracks=None, autoplay=False, loop=False):
        self.timelines.append({"name": name, "length": length, "autoplay": autoplay, "loop": loop,
                               "tracks": [{"name": n, "keys": k} for n, k in (tracks or {}).items()]})
        return self

    def widget(self, cls, name, parent=None):
        self.widgets.append({"class": cls, "name": name, **({"parent": parent} if parent else {})})
        return self

    def graph(self, name="EventGraph"):
        if name not in self.graphs:
            self.graphs[name] = Graph(name)
        return self.graphs[name]

    def spec(self):
        spec = {"kind": "blueprint", "path": self.path, "parent": self.parent, "type": self.type,
                "interfaces": self.interfaces, "variables": self.variables, "components": self.components,
                "dispatchers": self.dispatchers, "functions": self.functions, "timelines": self.timelines,
                "graphs": [{"name": g.name, "ops": g.ops} for g in self.graphs.values()]}
        if self.factory:
            spec["factory"] = self.factory
        if self.widgets:
            spec["widgets"] = self.widgets
        if self.inherited:
            spec["inherited"] = self.inherited
        if self.default_values:
            spec["defaults"] = self.default_values
        return spec


def write(out_dir, files):
    """files: {file stem: [assets]}"""
    os.makedirs(out_dir, exist_ok=True)
    for name in os.listdir(out_dir):
        if name.endswith(".json"):
            os.remove(os.path.join(out_dir, name))
    for stem, assets in files.items():
        with open(os.path.join(out_dir, stem + ".json"), "w", encoding="utf-8") as f:
            json.dump({"assets": [a.spec() for a in assets]}, f, indent=1)
