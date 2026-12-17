"""Round-trip test suite. Run: python suite.py  -> writes Specs/*.json for -run=BPRoundTripAuthor.

The hand-made tests from milestones 1-3 (BP_RT_Branch ... BP_RT_Variables) were built in the editor
and are not regenerated here.
"""
import os
import sys
from rtgen import *

SPECS = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "Specs")

# ---------------------------------------------------------------- support assets

E_STATE = Enum("E_RT_State", ["Idle", "Moving", "Attacking", "Dead"])
S_ITEM = Struct("S_RT_Item", [("Name", "string", None), ("Count", "int", "1"), ("Weight", "float", "0.5")])

BPI = Blueprint("BPI_RT_Interact", type="interface", folder=SUPPORT)
BPI.function("Interact", inputs=[("Instigator", "object:/Script/Engine.Actor")])
BPI.function("GetLabel", outputs=[("Label", "string")])

SPAWNABLE = Blueprint("BP_RTS_Spawnable", folder=SUPPORT).var("Payload", "int", 0, exposeOnSpawn=True)
g = SPAWNABLE.graph()
g.chain(g.event("ReceiveBeginPlay"), g.print(g.call("KismetStringLibrary.Conv_IntToString", InInt=g.get("Payload"))))

HUD = (Blueprint("W_RTS_Hud", parent="/Script/UMG.UserWidget", factory="/Script/UMGEditor.WidgetBlueprintFactory", folder=SUPPORT)
       .widget("/Script/UMG.CanvasPanel", "Root").widget("/Script/UMG.TextBlock", "Label", "Root"))

LIB = Blueprint("BP_RT_FunctionLibrary", parent="/Script/Engine.BlueprintFunctionLibrary", type="library")
g = LIB.function("Clamp01", inputs=[("X", "float")], outputs=[("Result", "float")], pure=True)
clamp = g.call("KismetMathLibrary.FClamp", Value=g.entry["X"], Min=0.0, Max=1.0)
g.link(clamp, g.result["Result"])
g.chain(g.entry, g.result)
g = LIB.function("LogTwice", inputs=[("Msg", "string")])
g.chain(g.entry, g.print(g.entry["Msg"]), g.print(g.entry["Msg"]))

support = [E_STATE, S_ITEM, BPI, SPAWNABLE, HUD, LIB]


def to_str(g, pin, kind="int"):
    func = {"int": "Conv_IntToString", "float": "Conv_DoubleToString", "bool": "Conv_BoolToString",
            "name": "Conv_NameToString", "object": "Conv_ObjectToString", "vector": "Conv_VectorToString"}[kind]
    arg = {"int": "InInt", "float": "InDouble", "bool": "InBool", "name": "InName", "object": "InObj", "vector": "InVec"}[kind]
    return g.call(f"KismetStringLibrary.{func}", **{arg: pin})


# ---------------------------------------------------------------- compiler-expanded nodes (milestone 4)

def switch_int():
    bp = Blueprint("BP_RT_SwitchInt").var("Mode", "int", 1)
    g = bp.graph()
    sw = g.switch_int(3, g.get("Mode"))
    g.chain(g.event("ReceiveBeginPlay"), sw)
    for i in range(3):
        g.chain(sw[str(i)], g.print(f"case {i}"))
    g.chain(sw["Default"], g.print("default"))
    return bp


def switch_string():
    bp = Blueprint("BP_RT_SwitchString").var("Command", "string", "beta").var("Key", "name", "Jump")
    g = bp.graph()
    sw = g.switch_string(["alpha", "beta", "gamma"], g.get("Command"))
    sn = g.switch_name(["Jump", "Crouch"], g.get("Key"))
    g.chain(g.event("ReceiveBeginPlay"), sw)
    for name in ["alpha", "beta", "gamma"]:
        g.chain(sw[name], g.print(name))
    g.chain(sw["Default"], sn)
    g.chain(sn["Jump"], g.print("jump"))
    g.chain(sn["Crouch"], g.print("crouch"))
    return bp


def switch_enum():
    bp = Blueprint("BP_RT_SwitchEnum").var("State", f"enum:{E_STATE.obj}", E_STATE.value("Moving"))
    g = bp.graph()
    sw = g.switch_enum(E_STATE.obj, g.get("State"))
    g.chain(g.event("ReceiveBeginPlay"), sw)
    for i, value in enumerate(E_STATE.values):
        g.chain(sw[value], g.print(f"state {value}"))
    return bp


def select():
    bp = Blueprint("BP_RT_Select").var("Index", "int", 1).var("bFast", "bool", True)
    g = bp.graph()
    p1, p2 = g.print(None), g.print(None)
    s1 = g.node("K2Node_Select", addpins=1)
    g.link(s1.out, p1["InString"])
    g.pins(s1, {"Index": g.get("Index"), "Option 0": "zero", "Option 1": "one", "Option 2": "two"})
    s2 = g.node("K2Node_Select")
    g.link(s2.out, p2["Duration"])
    g.pins(s2, {"Index": g.get("bFast"), "Option 0": 5.0, "Option 1": 0.5})
    g.chain(g.event("ReceiveBeginPlay"), p1, p2)
    return bp


def spawn_actor():
    bp = Blueprint("BP_RT_SpawnActor").var("Spawned", f"object:{SPAWNABLE.cls}")
    g = bp.graph()
    spawn = g.spawn(SPAWNABLE.cls, g.call("Actor.GetTransform"), Payload=42)
    g.chain(g.event("ReceiveBeginPlay"), spawn, g.set_var("Spawned", spawn.out),
            g.print(g.call("KismetSystemLibrary.GetDisplayName", Object=spawn.out)))
    return bp


def create_widget():
    bp = Blueprint("BP_RT_CreateWidget")
    g = bp.graph()
    widget = g.create_widget(HUD.cls, OwningPlayer=g.call("GameplayStatics.GetPlayerController", PlayerIndex=0))
    add = g.call("UserWidget.AddToViewport", target=widget.out, ZOrder=2)
    g.chain(g.event("ReceiveBeginPlay"), widget, add)
    return bp


def timeline():
    bp = Blueprint("BP_RT_Timeline").timeline("Fade", 2.0, {"Alpha": [[0, 0], [2, 1]]})
    g = bp.graph()
    tl = g.timeline("Fade")
    g.chain(g.event("ReceiveBeginPlay"), tl["PlayFromStart"])
    g.chain(tl["Update"], g.print(to_str(g, tl["Alpha"], "float")))
    g.chain(tl["Finished"], g.print("faded"))
    return bp


def delegates():
    bp = Blueprint("BP_RT_Delegates").dispatcher("OnScored", [("Points", "int")])
    g = bp.graph()
    handler = g.custom_event("HandleScored", [("Points", "int")])
    g.chain(handler, g.print(to_str(g, handler["Points"])))
    g.chain(g.event("ReceiveBeginPlay"), g.add_delegate("OnScored", handler), g.call_delegate("OnScored", Points=5))
    return bp


def timers():
    bp = Blueprint("BP_RT_Timers").var("Handle", "struct:/Script/Engine.TimerHandle").var("Ticks", "int", 0)
    g = bp.graph()
    tock = g.custom_event("Tock")
    set_timer = g.call("KismetSystemLibrary.K2_SetTimerDelegate", Time=0.5, bLooping=True)
    g.link(tock["OutputDelegate"], set_timer["Delegate"])
    by_name = g.call("KismetSystemLibrary.K2_SetTimer", Object=g.self_node()["self"], FunctionName="Tock", Time=3.0)
    g.chain(g.event("ReceiveBeginPlay"), set_timer, g.set_var("Handle", set_timer.out), by_name)
    inc = g.call("KismetMathLibrary.Add_IntInt", A=g.get("Ticks"), B=1)
    stop = g.branch(g.call("KismetMathLibrary.Greater_IntInt", A=g.get("Ticks"), B=3))
    clear = g.call("KismetSystemLibrary.K2_ClearAndInvalidateTimerHandle", Handle=g.get("Handle"))
    g.chain(tock, g.set_var("Ticks", inc), stop)
    g.chain(stop["then"], clear)
    return bp


def interface_impl():
    bp = Blueprint("BP_RT_Interface", interfaces=[BPI.cls])
    g = bp.graph()
    interact = g.event("Interact", owner=BPI.cls)
    g.chain(interact, g.print(g.call("KismetSystemLibrary.GetDisplayName", Object=interact["Instigator"])))
    label = bp.graph("GetLabel")
    label.chain(label.entry, label.result)
    label.set(label.result["Label"], "interactive")
    msg = g.message(BPI.cls, "Interact", target=g.self_node()["self"], Instigator=g.self_node()["self"])
    get_label = g.message(BPI.cls, "GetLabel", target=g.self_node()["self"])
    implements = g.branch(g.call("KismetSystemLibrary.DoesImplementInterface", TestObject=g.self_node()["self"], Interface=BPI.cls))
    g.chain(g.event("ReceiveBeginPlay"), implements, msg, get_label, g.print(get_label["Label"]))
    return bp


def structs():
    bp = Blueprint("BP_RT_Structs").var("Item", f"struct:{S_ITEM.obj}").var("Where", "vector")
    g = bp.graph()
    make = g.make_struct(S_ITEM.obj, Name="Sword", Count=3, Weight=2.5)
    brk = g.break_struct(S_ITEM.obj, g.get("Item"))
    vec = g.call("KismetMathLibrary.MakeVector", X=1.0, Y=2.0, Z=3.0)
    bvec = g.call("KismetMathLibrary.BreakVector", InVec=g.get("Where"))
    g.chain(g.event("ReceiveBeginPlay"), g.set_var("Item", make), g.print(brk["Name"]),
            g.set_var("Where", vec), g.print(to_str(g, bvec["Z"], "float")))
    return bp


def containers():
    bp = (Blueprint("BP_RT_Containers").var("Names", "array<string>").var("Scores", "map<string,int>")
          .var("Labels", "set<name>"))
    g = bp.graph()
    add = g.call("KismetArrayLibrary.Array_Add", TargetArray=g.get("Names"), NewItem="Ada")
    length = g.call("KismetArrayLibrary.Array_Length", TargetArray=g.get("Names"))
    get = g.node("K2Node_GetArrayItem")
    g.pins(get, {"Array": g.get("Names"), "Dimension 1": 0})
    contains = g.branch(g.call("KismetArrayLibrary.Array_Contains", TargetArray=g.get("Names"), ItemToFind="Ada"))
    map_add = g.call("BlueprintMapLibrary.Map_Add", TargetMap=g.get("Scores"), Key="Ada", Value=10)
    map_find = g.call("BlueprintMapLibrary.Map_Find", TargetMap=g.get("Scores"), Key="Ada")
    set_add = g.call("BlueprintSetLibrary.Set_Add", TargetSet=g.get("Labels"), NewItem="Hero")
    set_has = g.call("BlueprintSetLibrary.Set_Contains", TargetSet=g.get("Labels"), ItemToFind="Hero")
    g.chain(g.event("ReceiveBeginPlay"), add, g.print(to_str(g, length.out)), g.print(get["Output"]), contains)
    g.chain(contains["then"], map_add, g.print(to_str(g, map_find["Value"])), set_add, g.print(to_str(g, set_has.out, "bool")))
    return bp


def text_format():
    bp = Blueprint("BP_RT_TextFormat").var("Who", "string", "Ada").var("Count", "int", 3)
    g = bp.graph()
    fmt = g.format_text("{Who} has {Count} items", Who=g.get("Who"), Count=g.get("Count"))
    append = g.node("K2Node_CommutativeAssociativeBinaryOperator",
                    {"FunctionReference": member_ref("KismetStringLibrary.Concat_StrStr")}, addpins=1)
    g.pins(append, {"A": "[", "B": g.get("Who"), "C": "]"})
    g.chain(g.event("ReceiveBeginPlay"), g.print(g.call("KismetTextLibrary.Conv_TextToString", InText=fmt["Result"])),
            g.print(append.out))
    return bp


def math():
    bp = Blueprint("BP_RT_Math").var("Level", "int", 4).var("Base", "float", 10.0)
    f = bp.function("ComputeDamage", inputs=[("Base", "float"), ("Level", "int")], outputs=[("Damage", "float")], pure=True)
    scale = f.call("KismetMathLibrary.Add_DoubleDouble", A=1.0,
                   B=f.call("KismetMathLibrary.Multiply_DoubleDouble",
                            A=f.call("KismetMathLibrary.Conv_IntToDouble", InInt=f.entry["Level"]), B=0.1))
    clamped = f.call("KismetMathLibrary.FClamp", Value=f.call("KismetMathLibrary.Multiply_DoubleDouble", A=f.entry["Base"], B=scale),
                     Min=0.0, Max=100.0)
    f.link(clamped, f.result["Damage"])
    f.chain(f.entry, f.result)
    g = bp.graph()
    dmg = g.call("self.ComputeDamage", Base=g.get("Base"), Level=g.get("Level"))
    promo = g.node("K2Node_PromotableOperator", {"FunctionReference": member_ref("KismetMathLibrary.Multiply_DoubleDouble")})
    g.pins(promo, {"A": dmg, "B": 2.0})
    g.chain(g.event("ReceiveBeginPlay"), g.print(to_str(g, promo.out, "float")))
    return bp


def loops2():
    bp = Blueprint("BP_RT_Loops2").var("Counter", "int", 0)
    g = bp.graph()
    brk = g.macro("ForLoopWithBreak", FirstIndex=0, LastIndex=10)
    stop = g.branch(g.call("KismetMathLibrary.EqualEqual_IntInt", A=brk["Index"], B=3))
    g.chain(brk["LoopBody"], stop)
    g.chain(stop["then"], brk["Break"])
    g.chain(stop["else"], g.print(to_str(g, brk["Index"])))
    wl = g.macro("WhileLoop", Condition=g.call("KismetMathLibrary.Less_IntInt", A=g.get("Counter"), B=5))
    g.chain(wl["LoopBody"], g.set_var("Counter", g.call("KismetMathLibrary.Add_IntInt", A=g.get("Counter"), B=1)))
    arr = g.node("K2Node_MakeArray", addpins=2)
    rev = g.macro("ReverseForEachLoop")
    show = g.print(None)
    g.link(rev["ArrayElement"], show["InString"])
    g.link(arr["Array"], rev["Array"])
    g.pins(arr, {"[0]": "a", "[1]": "b", "[2]": "c"})
    g.chain(rev["LoopBody"], show)
    g.chain(g.event("ReceiveBeginPlay"), brk)
    g.chain(brk["Completed"], wl)
    g.chain(wl["Completed"], rev)
    return bp


def components():
    bp = (Blueprint("BP_RT_Components").component("Box", "/Script/Engine.BoxComponent")
          .component("Mesh", "/Script/Engine.StaticMeshComponent", parent="Box"))
    g = bp.graph()
    vis = g.call("SceneComponent.SetVisibility", target=g.get("Mesh"), bNewVisibility=False)
    move = g.call("SceneComponent.K2_SetRelativeLocation", target=g.get("Box"),
                  NewLocation=g.call("KismetMathLibrary.MakeVector", X=0.0, Y=0.0, Z=50.0))
    found = g.call("Actor.GetComponentByClass", ComponentClass="/Script/Engine.StaticMeshComponent")
    add = g.node("K2Node_AddComponentByClass")
    g.set(add["Class"], "/Script/Engine.PointLightComponent")
    g.chain(g.event("ReceiveBeginPlay"), vis, move, add, g.print(to_str(g, found.out, "object")))
    overlap = g.bound_event("Box", "OnComponentBeginOverlap")
    g.chain(overlap, g.print(g.call("KismetSystemLibrary.GetDisplayName", Object=overlap["OtherActor"])))
    return bp


def custom_events():
    bp = Blueprint("BP_RT_CustomEvents")
    g = bp.graph()
    fire = g.custom_event("Fire", [("Count", "int"), ("Label", "string")])
    g.chain(fire, g.print(fire["Label"]), g.print(to_str(g, fire["Count"])))
    g.chain(g.event("ReceiveBeginPlay"), g.call("self.Fire", Count=2, Label="bang"), g.call("self.Fire", Count=3, Label="boom"))
    return bp


def construction_script():
    bp = Blueprint("BP_RT_ConstructionScript").var("Size", "float", 2.0)
    g = bp.graph("UserConstructionScript")
    scale = g.call("Actor.SetActorScale3D",
                   NewScale3D=g.call("KismetMathLibrary.MakeVector", X=g.get("Size"), Y=g.get("Size"), Z=1.0))
    g.chain(g.entry, scale, g.print("constructed"))
    return bp


def local_vars():
    bp = Blueprint("BP_RT_LocalVars")
    f = bp.function("SumArray", inputs=[("Values", "array<int>")], outputs=[("Total", "int")], locals=[("Sum", "int", 0)])
    loop = f.macro("ForEachLoop")
    f.link(f.entry["Values"], loop["Array"])
    f.chain(f.entry, loop)
    f.chain(loop["LoopBody"], f.set_var("Sum", f.call("KismetMathLibrary.Add_IntInt", A=f.get("Sum", local=True), B=loop["Array Element"]), local=True))
    f.chain(loop["Completed"], f.result)
    f.link(f.get("Sum", local=True), f.result["Total"])
    g = bp.graph()
    arr = g.node("K2Node_MakeArray", addpins=2)
    total = g.call("self.SumArray", Values=arr["Array"])
    g.pins(arr, {"[0]": 1, "[1]": 2, "[2]": 3})
    g.chain(g.event("ReceiveBeginPlay"), total, g.print(to_str(g, total["Total"])))
    return bp


def pure_const():
    bp = Blueprint("BP_RT_PureConst").var("Value", "float", 8.0)
    half = bp.function("GetHalf", inputs=[("X", "float")], outputs=[("Half", "float")], pure=True)
    half.link(half.call("KismetMathLibrary.Divide_DoubleDouble", A=half.entry["X"], B=2.0), half.result["Half"])
    half.chain(half.entry, half.result)
    desc = bp.function("Describe", outputs=[("Text", "string")], const=True)
    desc.link(to_str(desc, desc.get("Value"), "float"), desc.result["Text"])
    desc.chain(desc.entry, desc.result)
    g = bp.graph()
    h = g.call("self.GetHalf", X=g.get("Value"))
    sum_ = g.call("KismetMathLibrary.Add_DoubleDouble", A=h, B=h)
    d = g.call("self.Describe")
    g.chain(g.event("ReceiveBeginPlay"), g.print(to_str(g, sum_.out, "float")), d, g.print(d["Text"]))
    return bp


def enum_ops():
    bp = Blueprint("BP_RT_EnumOps").var("State", f"enum:{E_STATE.obj}", E_STATE.value("Idle"))
    g = bp.graph()
    eq = g.node("K2Node_EnumEquality")
    g.pins(eq, {"A": g.get("State")})
    g.set(eq["B"], E_STATE.value("Dead"))
    name = g.node("K2Node_GetEnumeratorNameAsString")
    g.pins(name, {"Enumerator": g.get("State")})
    br = g.branch(eq)
    g.chain(g.event("ReceiveBeginPlay"), g.print(name.out), br)
    g.chain(br["then"], g.print("dead"))
    g.chain(br["else"], g.set_var("State", E_STATE.value("Moving")))
    return bp


def class_defaults():
    bp = Blueprint("BP_RT_ClassDefaults")
    g = bp.graph()
    cdo = g.class_defaults(SPAWNABLE.cls)
    child = g.call("KismetMathLibrary.ClassIsChildOf", TestClass=g.call("KismetSystemLibrary.GetObjectClass", Object=g.self_node()["self"]),
                   ParentClass=ACTOR)
    g.chain(g.event("ReceiveBeginPlay"), g.print(to_str(g, cdo["Payload"])), g.print(to_str(g, child.out, "bool")))
    return bp


def latent2():
    bp = Blueprint("BP_RT_Latent2").component("Root", "/Script/Engine.SceneComponent")
    g = bp.graph()
    move = g.call("KismetSystemLibrary.MoveComponentTo", Component=g.get("Root"),
                  TargetRelativeLocation=g.call("KismetMathLibrary.MakeVector", X=100.0, Y=0.0, Z=0.0), OverTime=1.5)
    g.chain(g.event("ReceiveBeginPlay"), g.call("KismetSystemLibrary.RetriggerableDelay", Duration=0.2), move["Move"])
    g.chain(move, g.call("KismetSystemLibrary.Delay", Duration=1.0), g.print("moved"))
    return bp


def async_nodes():
    bp = Blueprint("BP_RT_Async").var("MeshRef", "softobject:/Script/Engine.StaticMesh")
    g = bp.graph()
    load = g.node("K2Node_LoadAsset")
    g.pins(load, {"Asset": g.get("MeshRef")})
    save = g.node("K2Node_AsyncAction", {"ProxyFactoryFunctionName": "AsyncLoadGameFromSlot",
                                         "ProxyFactoryClass": "/Script/Engine.AsyncActionHandleSaveGame",
                                         "ProxyClass": "/Script/Engine.AsyncActionHandleSaveGame",
                                         "ProxyActivateFunctionName": "Activate"})
    g.pins(save, {"SlotName": "slot0", "UserIndex": 0})
    g.chain(g.event("ReceiveBeginPlay"), load, save)
    g.chain(load["Completed"], g.print(to_str(g, load["Object"], "object")))
    g.chain(save["Completed"], g.print(to_str(g, save["bSuccess"], "bool")))
    return bp


def more_flow():
    bp = Blueprint("BP_RT_MoreFlow")
    g = bp.graph()
    tick = g.event("ReceiveTick")
    don = g.macro("Do N", N=3)
    multi = g.node("K2Node_MultiGate", addpins=1)
    g.chain(tick, don)
    g.chain(don["Exit"], multi)
    for i in range(3):
        g.chain(multi[f"Out {i}"], g.print(f"gate {i}"))
    return bp


def casts2():
    bp = Blueprint("BP_RT_Casts2")
    g = bp.graph()
    found = g.call("GameplayStatics.GetActorOfClass", ActorClass=SPAWNABLE.cls)
    cast = g.cast(SPAWNABLE.cls, found)
    pure = g.cast("/Script/Engine.Pawn", g.call("GameplayStatics.GetPlayerPawn", PlayerIndex=0), pure=True)
    valid = g.branch(g.call("KismetSystemLibrary.IsValid", Object=pure["$out"]))
    g.chain(g.event("ReceiveBeginPlay"), found, cast, g.print(to_str(g, cast["$out"], "object")))
    g.chain(cast["CastFailed"], valid)
    g.chain(valid["then"], g.print("pawn"))
    return bp


def library_user():
    bp = Blueprint("BP_RT_LibraryUser")
    g = bp.graph()
    clamp = g.call(f"{LIB.cls}:Clamp01", X=1.7)
    g.chain(g.event("ReceiveBeginPlay"), g.call(f"{LIB.cls}:LogTwice", Msg="twice"), g.print(to_str(g, clamp["Result"], "float")))
    return bp


def widget_graph():
    bp = (Blueprint("W_RT_Widget", parent="/Script/UMG.UserWidget", factory="/Script/UMGEditor.WidgetBlueprintFactory")
          .var("Title", "text", "Hello").widget("/Script/UMG.VerticalBox", "Root")
          .widget("/Script/UMG.TextBlock", "Header", "Root").widget("/Script/UMG.Button", "Confirm", "Root"))
    g = bp.graph()
    clicked = g.node("K2Node_ComponentBoundEvent", bound={"component": "Confirm", "delegate": "OnClicked"})
    g.chain(clicked, g.call("/Script/UMG.TextBlock:SetText", target=g.get("Header"), InText=g.get("Title")))
    pre = g.event("PreConstruct", owner="/Script/UMG.UserWidget")
    br = g.branch(pre["IsDesignTime"])
    g.chain(pre, br)
    g.chain(br["else"], g.print("runtime"))
    g.chain(g.event("Construct", owner="/Script/UMG.UserWidget"), g.print(g.call("KismetTextLibrary.Conv_TextToString", InText=g.get("Title"))))
    return bp


def subsystems():
    """Subsystem getters of every kind; one getter feeds several calls."""
    bp = Blueprint("BP_RT_Subsystems")
    g = bp.graph()
    replay = g.node("K2Node_GetSubsystem", {"CustomClass": "/Script/Engine.ReplaySubsystem"})
    recording = g.branch(g.call("/Script/Engine.ReplaySubsystem:IsRecording", target=replay["ReturnValue"]))
    name = g.call("/Script/Engine.ReplaySubsystem:GetActiveReplayName", target=replay["ReturnValue"])
    devices = g.node("K2Node_GetEngineSubsystem", {"CustomClass": "/Script/Engine.InputDeviceSubsystem"})
    clear = g.call("/Script/Engine.InputDeviceSubsystem:RemoveAllDeviceProperties", target=devices["ReturnValue"])
    stats = g.node("K2Node_GetSubsystem", {"CustomClass": "/Script/Engine.ViewportStatsSubsystem"})
    remove = g.call("/Script/Engine.ViewportStatsSubsystem:RemoveDisplayDelegate", target=stats["ReturnValue"], IndexToRemove=0)
    from_pc = g.node("K2Node_GetSubsystemFromPC", {"CustomClass": "/Script/EnhancedInput.EnhancedInputLocalPlayerSubsystem"})
    g.link(g.call("GameplayStatics.GetPlayerController", PlayerIndex=0).out, from_pc["PlayerController"])
    valid = g.branch(g.call("KismetSystemLibrary.IsValid", Object=from_pc["ReturnValue"]))
    g.chain(g.event("ReceiveBeginPlay"), recording)
    g.chain(recording["then"], g.print(name.out))
    g.chain(recording["else"], clear, remove, valid)
    g.chain(valid["then"], g.print("valid"))
    return bp


def widget_subsystems():
    bp = (Blueprint("W_RT_Subsystems", parent="/Script/UMG.UserWidget", factory="/Script/UMGEditor.WidgetBlueprintFactory")
          .widget("/Script/UMG.CanvasPanel", "Root"))
    g = bp.graph()
    local_sub = g.node("K2Node_GetSubsystem", {"CustomClass": "/Script/EnhancedInput.EnhancedInputLocalPlayerSubsystem"})
    sub_name = g.call("KismetSystemLibrary.GetDisplayName", Object=local_sub["ReturnValue"])
    replay = g.node("K2Node_GetSubsystem", {"CustomClass": "/Script/Engine.ReplaySubsystem"})
    playing = g.branch(g.call("/Script/Engine.ReplaySubsystem:IsPlaying", target=replay["ReturnValue"]))
    g.chain(g.event("Construct", owner="/Script/UMG.UserWidget"),
            g.print(sub_name.out), playing)
    g.chain(playing["then"], g.print("replay"))
    return bp


def interface_casts():
    """Impure and pure casts from interface references, which compile to interface cast tokens."""
    bp = (Blueprint("BP_RT_InterfaceCasts").var("Things", f"array<interface:{BPI.cls}>").var("Thing", f"interface:{BPI.cls}"))
    g = bp.graph()
    each = g.macro("ForEachLoop", Array=g.get("Things"))
    to_component = g.cast("/Script/Engine.ActorComponent", each["Array Element"])
    g.chain(g.event("ReceiveBeginPlay"), each)
    g.chain(each["LoopBody"], to_component)
    owner = g.call("/Script/Engine.ActorComponent:GetOwner", target=to_component["AsActor Component"])
    g.chain(to_component["then"], g.print(g.call("KismetSystemLibrary.GetDisplayName", Object=owner.out).out))
    to_actor = g.cast("/Script/Engine.Actor", g.get("Thing"), pure=True)
    br = g.branch(to_actor["bSuccess"])
    g.chain(each["Completed"], br)
    g.chain(br["then"], g.print(g.call("KismetSystemLibrary.GetDisplayName", Object=to_actor["AsActor"]).out))
    return bp


def add_component_nodes():
    """Add Component nodes keep their component template in the blueprint; one deferred by an exposed property set."""
    bp = Blueprint("BP_RT_AddComponentNodes")
    g = bp.graph()
    add_ref = "(MemberName=\"AddComponent\",bSelfContext=True)"
    light = g.node("K2Node_AddComponent", {"FunctionReference": add_ref, "TemplateType": "/Script/Engine.PointLightComponent"},
                   templateProps={"RelativeLocation": "(X=0,Y=0,Z=120)", "Intensity": "2500"})
    mesh = g.node("K2Node_AddComponent", {"FunctionReference": add_ref, "TemplateType": "/Script/Engine.StaticMeshComponent"})
    g.chain(g.event("ReceiveBeginPlay"), light, mesh, g.call("SceneComponent.SetVisibility", target=light.out, bNewVisibility=False))
    return bp


# ---------------------------------------------------------------- layout (checked on the rebuilt graph only)

def layout_events():
    """Several events into one node, one of them after a long chain; a sequence whose outputs rejoin."""
    bp = Blueprint("BP_RT_LayoutEvents").var("Hits", "int", 0)
    g = bp.graph()
    shared = g.print("shared")
    begin = g.event("ReceiveBeginPlay")
    g.chain(begin, g.print("one"), g.print("two"), g.print("three"), g.set_var("Hits", 1), shared)
    first = g.custom_event("PingA")
    second = g.custom_event("PingB")
    third = g.custom_event("PingC")
    g.chain(first, shared)
    g.chain(second, shared)
    g.chain(third, shared)
    g.chain(shared, g.print("after"))
    seq = g.seq(3)
    g.chain(g.event("ReceiveDestroyed"), seq)
    join = g.print("joined")
    g.chain(seq["then_0"], g.print("left"), join)
    g.chain(seq["then_1"], g.print("middle"), join)
    g.chain(seq["then_2"], join)
    return bp


def layout_bindings():
    """Delegate bindings at the end of long chains: the bound events belong under the bind nodes."""
    bp = (Blueprint("BP_RT_LayoutBindings").dispatcher("OnPing", [("Count", "int")])
          .var("Handle", "struct:/Script/Engine.TimerHandle"))
    g = bp.graph()
    on_ping = g.custom_event("HandlePing", [("Count", "int")])
    g.chain(on_ping, g.print(to_str(g, on_ping["Count"])))
    tick = g.custom_event("HandleTick")
    g.chain(tick, g.print("tick"), g.call_delegate("OnPing", Count=2))
    bind = g.add_delegate("OnPing", on_ping)
    timer = g.call("KismetSystemLibrary.K2_SetTimerDelegate", Time=1.0, bLooping=True)
    g.link(tick["OutputDelegate"], timer["Delegate"])
    g.chain(g.event("ReceiveBeginPlay"), g.print("a"), g.print("b"), g.print("c"), g.print("d"), bind,
            g.print("e"), g.print("f"), timer, g.set_var("Handle", timer.out))
    return bp


def layout_widget():
    """Hover events of two buttons share one node; clicks have their own chains."""
    bp = (Blueprint("W_RT_LayoutWidget", parent="/Script/UMG.UserWidget", factory="/Script/UMGEditor.WidgetBlueprintFactory")
          .widget("/Script/UMG.VerticalBox", "Root")
          .widget("/Script/UMG.Button", "Play", "Root").widget("/Script/UMG.Button", "Quit", "Root"))
    g = bp.graph()
    hover = g.print("hover sound")
    for button in ("Play", "Quit"):
        hovered = g.node("K2Node_ComponentBoundEvent", bound={"component": button, "delegate": "OnHovered"})
        g.chain(hovered, hover)
        clicked = g.node("K2Node_ComponentBoundEvent", bound={"component": button, "delegate": "OnClicked"})
        g.chain(clicked, g.print(f"{button} clicked"), g.print(f"{button} done"))
    g.chain(g.event("Construct", owner="/Script/UMG.UserWidget"), g.print("built"), g.print("ready"))
    return bp


def layout_flow():
    """Branch outputs and later sequence outputs get their own rows; pure inputs keep off exec wires."""
    bp = Blueprint("BP_RT_LayoutFlow").var("Target", "object:/Script/Engine.Actor").var("Powered", "bool", True).var("Count", "int", 0)
    g = bp.graph()
    valid = g.macro("IsValid", InputObject=g.get("Target"))
    hidden = g.call("Actor.HasAuthority", target=g.get("Target"))
    both = g.call("KismetMathLibrary.BooleanAND", A=g.call("KismetMathLibrary.Not_PreBool", A=hidden.out), B=g.get("Powered"))
    br = g.branch(both.out)
    g.link(g.event("ReceiveBeginPlay")["then"], valid["exec"])
    g.chain(valid["Is Valid"], br)
    g.chain(valid["Is Not Valid"], g.print("no target"), g.set_var("Count", 0))
    g.chain(br["then"], g.call("Actor.SetActorHiddenInGame", target=g.get("Target"), bNewHidden=True),
            g.set_var("Powered", g.call("KismetMathLibrary.Not_PreBool", A=g.get("Powered")).out))
    g.chain(br["else"], g.print(to_str(g, g.get("Count"))))
    seq = g.seq(4)
    g.chain(g.event("ReceiveDestroyed"), seq)
    for i in range(4):
        add = g.call("KismetMathLibrary.Add_IntInt", A=g.get("Count"), B=i)
        g.chain(seq[f"then_{i}"], g.set_var("Count", add.out),
                g.call("KismetSystemLibrary.K2_SetTimer", FunctionName=f"Tick{i}", Time=1.0 + i))
    return bp


def struct_breaks():
    """Members a struct inherits are broken on the struct itself: Matrix -> Plane -> X (from FVector)."""
    bp = Blueprint("BP_RT_StructBreaks").var("Xform", "struct:/Script/CoreUObject.Transform").var("Sum", "float", 0.0)
    g = bp.graph()
    matrix = g.break_struct("/Script/CoreUObject.Matrix", g.call("KismetMathLibrary.Conv_TransformToMatrix", Transform=g.get("Xform")).out)
    x_plane = g.break_struct("/Script/CoreUObject.Plane", matrix["XPlane"])
    y_plane = g.break_struct("/Script/CoreUObject.Plane", matrix["YPlane"])
    total = g.call("KismetMathLibrary.Add_DoubleDouble", A=x_plane["X"], B=y_plane["W"])
    g.chain(g.event("ReceiveBeginPlay"), g.set_var("Sum", total.out))
    return bp


def layout_tuck():
    """A short event row fits into free space on the left under a tree whose later rows step down to the right."""
    bp = Blueprint("BP_RT_LayoutTuck").var("Powered", "bool", True).var("Armed", "bool", False)
    g = bp.graph()
    first = g.branch(g.get("Powered"))
    g.chain(g.event("ReceiveBeginPlay"), g.print("start"), g.print("checking"), first)
    g.chain(first["then"], g.print("powered"), g.print("ready"))
    second = g.branch(g.get("Armed"))
    g.chain(first["else"], g.print("unpowered"), second)
    g.chain(second["then"], g.print("armed"))
    g.chain(second["else"], g.print("idle"), g.print("waiting"))
    g.chain(g.event("ReceiveDestroyed"), g.print("short"))
    return bp


# ---------------------------------------------------------------- larger, closer to real blueprints

def fibonacci():
    bp = Blueprint("BP_RT_Fibonacci")
    f = bp.function("Fib", inputs=[("N", "int")], outputs=[("Result", "int")], pure=False)
    small = f.branch(f.call("KismetMathLibrary.Less_IntInt", A=f.entry["N"], B=2))
    f.chain(f.entry, small)
    early = f.node("K2Node_FunctionResult")
    f.chain(small["then"], early)
    f.link(f.entry["N"], early["Result"])
    a = f.call("self.Fib", N=f.call("KismetMathLibrary.Subtract_IntInt", A=f.entry["N"], B=1))
    b = f.call("self.Fib", N=f.call("KismetMathLibrary.Subtract_IntInt", A=f.entry["N"], B=2))
    f.chain(small["else"], a, b, f.result)
    f.link(f.call("KismetMathLibrary.Add_IntInt", A=a["Result"], B=b["Result"]), f.result["Result"])

    it = bp.function("FibIter", inputs=[("N", "int")], outputs=[("Result", "int")],
                     locals=[("Prev", "int", 0), ("Cur", "int", 1), ("Next", "int", 0)])
    loop = it.macro("ForLoop", FirstIndex=2, LastIndex=it.entry["N"])
    nxt = it.set_var("Next", it.call("KismetMathLibrary.Add_IntInt", A=it.get("Prev", local=True), B=it.get("Cur", local=True)), local=True)
    it.chain(it.entry, loop)
    it.chain(loop["LoopBody"], nxt, it.set_var("Prev", it.get("Cur", local=True), local=True),
             it.set_var("Cur", it.get("Next", local=True), local=True))
    it.chain(loop["Completed"], it.result)
    it.link(it.get("Cur", local=True), it.result["Result"])

    g = bp.graph()
    outer = g.macro("ForLoop", FirstIndex=0, LastIndex=10)
    rec = g.call("self.Fib", N=outer["Index"])
    itr = g.call("self.FibIter", N=outer["Index"])
    same = g.branch(g.call("KismetMathLibrary.EqualEqual_IntInt", A=rec["Result"], B=itr["Result"]))
    line = g.call("KismetStringLibrary.Concat_StrStr", A=to_str(g, outer["Index"]), B=to_str(g, rec["Result"]))
    g.chain(g.event("ReceiveBeginPlay"), outer)
    g.chain(outer["LoopBody"], rec, itr, same)
    g.chain(same["then"], g.print(line))
    g.chain(same["else"], g.print("mismatch"))
    return bp


def bubble_sort():
    bp = Blueprint("BP_RT_BubbleSort").var("Data", "array<int>")
    f = bp.function("SortInts", inputs=[("Values", "array<int>")], outputs=[("Sorted", "array<int>")],
                    locals=[("Work", "array<int>"), ("Swapped", "bool", True), ("Temp", "int", 0)])
    wl = f.macro("WhileLoop", Condition=f.get("Swapped", local=True))
    set_work = f.set_var("Work", f.entry["Values"], local=True)
    f.chain(f.entry, set_work, wl)
    inner = f.macro("ForLoop", FirstIndex=0,
                    LastIndex=f.call("KismetMathLibrary.Subtract_IntInt",
                                     A=f.call("KismetArrayLibrary.Array_Length", TargetArray=f.get("Work", local=True)), B=2))
    f.chain(wl["LoopBody"], f.set_var("Swapped", False, local=True), inner)
    get_a = f.node("K2Node_GetArrayItem")
    f.pins(get_a, {"Array": f.get("Work", local=True), "Dimension 1": inner["Index"]})
    next_i = f.call("KismetMathLibrary.Add_IntInt", A=inner["Index"], B=1)
    get_b = f.node("K2Node_GetArrayItem")
    f.pins(get_b, {"Array": f.get("Work", local=True), "Dimension 1": next_i})
    gt = f.branch(f.call("KismetMathLibrary.Greater_IntInt", A=get_a["Output"], B=get_b["Output"]))
    f.chain(inner["LoopBody"], gt)
    set_a = f.call("KismetArrayLibrary.Array_Set", TargetArray=f.get("Work", local=True), Index=inner["Index"], Item=get_b["Output"])
    keep = f.set_var("Temp", get_a["Output"], local=True)
    set_b = f.call("KismetArrayLibrary.Array_Set", TargetArray=f.get("Work", local=True), Index=next_i, Item=f.get("Temp", local=True))
    f.chain(gt["then"], keep, set_a, set_b, f.set_var("Swapped", True, local=True))
    f.chain(wl["Completed"], f.result)
    f.link(f.get("Work", local=True), f.result["Sorted"])

    g = bp.graph()
    arr = g.node("K2Node_MakeArray", addpins=5)
    setter = g.set_var("Data")
    g.link(arr["Array"], setter["Data"])
    for i, v in enumerate([5, 3, 9, 1, 7, 2]):
        g.set(arr[f"[{i}]"], v)
    sort = g.call("self.SortInts", Values=g.get("Data"))
    each = g.macro("ForEachLoop")
    g.link(sort["Sorted"], each["Array"])
    g.chain(g.event("ReceiveBeginPlay"), setter, sort, each)
    g.chain(each["LoopBody"], g.print(to_str(g, each["Array Element"])))
    return bp


def inventory():
    bp = (Blueprint("BP_RT_Inventory").var("Items", "map<name,int>").var("Capacity", "int", 10)
          .dispatcher("OnInventoryChanged", [("ItemName", "name"), ("NewCount", "int")]))

    tot = bp.function("GetTotal", outputs=[("Total", "int")], pure=True, locals=[("Sum", "int", 0)])
    vals = tot.call("BlueprintMapLibrary.Map_Values", TargetMap=tot.get("Items"))
    each = tot.macro("ForEachLoop")
    tot.link(vals["Values"], each["Array"])
    tot.chain(tot.entry, vals, each)
    tot.chain(each["LoopBody"], tot.set_var("Sum", tot.call("KismetMathLibrary.Add_IntInt", A=tot.get("Sum", local=True), B=each["Array Element"]), local=True))
    tot.chain(each["Completed"], tot.result)
    tot.link(tot.get("Sum", local=True), tot.result["Total"])

    add = bp.function("AddItem", inputs=[("ItemName", "name"), ("Count", "int")], outputs=[("bAdded", "bool")],
                      locals=[("Current", "int", 0)])
    room = add.branch(add.call("KismetMathLibrary.LessEqual_IntInt",
                               A=add.call("KismetMathLibrary.Add_IntInt", A=add.call("self.GetTotal"), B=add.entry["Count"]),
                               B=add.get("Capacity")))
    add.chain(add.entry, room)
    full = add.node("K2Node_FunctionResult")
    add.chain(room["else"], add.print("inventory full"), full)
    add.set(full["bAdded"], False)
    find = add.call("BlueprintMapLibrary.Map_Find", TargetMap=add.get("Items"), Key=add.entry["ItemName"])
    has = add.branch(find["ReturnValue"])
    add.chain(room["then"], has)
    set_cur = add.set_var("Current", find["Value"], local=True)
    add.chain(has["then"], set_cur)
    newc = add.call("KismetMathLibrary.Add_IntInt", A=add.get("Current", local=True), B=add.entry["Count"])
    put = add.call("BlueprintMapLibrary.Map_Add", TargetMap=add.get("Items"), Key=add.entry["ItemName"], Value=newc)
    bc = add.call_delegate("OnInventoryChanged", ItemName=add.entry["ItemName"], NewCount=newc)
    add.chain(has["else"], put)
    add.link(set_cur["then"], put["execute"])
    add.chain(put, bc, add.result)
    add.set(add.result["bAdded"], True)

    rem = bp.function("RemoveItem", inputs=[("ItemName", "name")], outputs=[("bRemoved", "bool")])
    rm = rem.call("BlueprintMapLibrary.Map_Remove", TargetMap=rem.get("Items"), Key=rem.entry["ItemName"])
    rem.chain(rem.entry, rm, rem.call_delegate("OnInventoryChanged", ItemName=rem.entry["ItemName"], NewCount=0), rem.result)
    rem.link(rm.out, rem.result["bRemoved"])

    g = bp.graph()
    changed = g.custom_event("HandleChanged", [("ItemName", "name"), ("NewCount", "int")])
    g.chain(changed, g.print(g.call("KismetStringLibrary.Concat_StrStr", A=to_str(g, changed["ItemName"], "name"),
                                    B=to_str(g, changed["NewCount"]))))
    a1 = g.call("self.AddItem", ItemName="Wood", Count=4)
    a2 = g.call("self.AddItem", ItemName="Wood", Count=3)
    a3 = g.call("self.AddItem", ItemName="Stone", Count=5)
    r1 = g.call("self.RemoveItem", ItemName="Wood")
    g.chain(g.event("ReceiveBeginPlay"), g.add_delegate("OnInventoryChanged", changed), a1, a2, a3,
            g.print(to_str(g, a3["bAdded"], "bool")), r1, g.print(to_str(g, g.call("self.GetTotal"))))
    return bp


def state_machine():
    bp = (Blueprint("BP_RT_StateMachine").var("State", f"enum:{E_STATE.obj}", E_STATE.value("Idle"))
          .var("Travelled", "float", 0.0).var("Speed", "float", 200.0)
          .dispatcher("OnStateChanged", [("NewState", f"enum:{E_STATE.obj}")]))

    can = bp.function("CanTransition", inputs=[("From", f"enum:{E_STATE.obj}"), ("To", f"enum:{E_STATE.obj}")],
                      outputs=[("bOk", "bool")], pure=True)
    dead = can.node("K2Node_EnumEquality")
    can.pins(dead, {"A": can.entry["From"]})
    can.set(dead["B"], E_STATE.value("Dead"))
    same = can.node("K2Node_EnumEquality")
    can.pins(same, {"A": can.entry["From"], "B": can.entry["To"]})
    can.link(can.call("KismetMathLibrary.Not_PreBool", A=can.call("KismetMathLibrary.BooleanOR", A=dead, B=same)), can.result["bOk"])
    can.chain(can.entry, can.result)

    g = bp.graph()
    set_state = g.custom_event("SetState", [("NewState", f"enum:{E_STATE.obj}")])
    ok = g.branch(g.call("self.CanTransition", From=g.get("State"), To=set_state["NewState"]))
    g.chain(set_state, ok, g.set_var("State", set_state["NewState"]), g.call_delegate("OnStateChanged", NewState=set_state["NewState"]))

    tick = g.event("ReceiveTick")
    sw = g.switch_enum(E_STATE.obj, g.get("State"))
    g.chain(tick, sw)
    g.chain(sw["Idle"], g.call("self.SetState", NewState=E_STATE.value("Moving")))
    step = g.call("KismetMathLibrary.Multiply_DoubleDouble", A=g.get("Speed"), B=tick["DeltaSeconds"])
    offset = g.call("Actor.K2_AddActorWorldOffset", DeltaLocation=g.call("KismetMathLibrary.MakeVector", X=step, Y=0.0, Z=0.0))
    far = g.branch(g.call("KismetMathLibrary.Greater_DoubleDouble", A=g.get("Travelled"), B=1000.0))
    g.chain(sw["Moving"], offset,
            g.set_var("Travelled", g.call("KismetMathLibrary.Add_DoubleDouble", A=g.get("Travelled"), B=step)), far)
    g.chain(far["then"], g.call("self.SetState", NewState=E_STATE.value("Attacking")))
    once = g.macro("DoOnce")
    g.chain(sw["Attacking"], once)
    g.chain(once["Completed"], g.print("attack!"), g.call("KismetSystemLibrary.Delay", Duration=2.0),
            g.call("self.SetState", NewState=E_STATE.value("Dead")))
    g.chain(sw["Dead"], g.call("Actor.SetActorTickEnabled", bEnabled=False))

    changed = g.custom_event("OnChanged", [("NewState", f"enum:{E_STATE.obj}")])
    name = g.node("K2Node_GetEnumeratorNameAsString")
    g.pins(name, {"Enumerator": changed["NewState"]})
    g.chain(changed, g.print(name.out))
    g.chain(g.event("ReceiveBeginPlay"), g.add_delegate("OnStateChanged", changed))
    return bp


def nested_functions():
    bp = Blueprint("BP_RT_NestedFunctions").var("Log", "array<string>")
    inner = bp.function("Inner", inputs=[("X", "int")], outputs=[("Y", "int")])
    inner.chain(inner.entry, inner.call("KismetArrayLibrary.Array_Add", TargetArray=inner.get("Log"), NewItem="inner"), inner.result)
    inner.link(inner.call("KismetMathLibrary.Add_IntInt", A=inner.entry["X"], B=1), inner.result["Y"])

    middle = bp.function("Middle", inputs=[("X", "int")], outputs=[("Y", "int"), ("bBig", "bool")], locals=[("Tmp", "int", 0)])
    call_inner = middle.call("self.Inner", X=middle.call("KismetMathLibrary.Multiply_IntInt", A=middle.entry["X"], B=2))
    big = middle.branch(middle.call("KismetMathLibrary.Greater_IntInt", A=call_inner["Y"], B=10))
    middle.chain(middle.entry, call_inner, middle.set_var("Tmp", call_inner["Y"], local=True), big)
    small_ret = middle.node("K2Node_FunctionResult")
    middle.chain(big["else"], small_ret)
    middle.link(middle.get("Tmp", local=True), small_ret["Y"])
    middle.set(small_ret["bBig"], False)
    middle.chain(big["then"], middle.result)
    middle.link(middle.get("Tmp", local=True), middle.result["Y"])
    middle.set(middle.result["bBig"], True)

    outer = bp.function("Outer", inputs=[("Start", "int")], outputs=[("Total", "int")], locals=[("Acc", "int", 0)])
    loop = outer.macro("ForLoop", FirstIndex=outer.entry["Start"],
                       LastIndex=outer.call("KismetMathLibrary.Add_IntInt", A=outer.entry["Start"], B=4))
    mid = outer.call("self.Middle", X=loop["Index"])
    br = outer.branch(mid["bBig"])
    outer.chain(outer.entry, loop)
    outer.chain(loop["LoopBody"], mid, br)
    outer.chain(br["then"], outer.set_var("Acc", outer.call("KismetMathLibrary.Add_IntInt", A=outer.get("Acc", local=True), B=mid["Y"]), local=True))
    outer.chain(loop["Completed"], outer.result)
    outer.link(outer.get("Acc", local=True), outer.result["Total"])

    g = bp.graph()
    total = g.call("self.Outer", Start=1)
    count = g.call("KismetArrayLibrary.Array_Length", TargetArray=g.get("Log"))
    g.chain(g.event("ReceiveBeginPlay"), total, g.print(to_str(g, total["Total"])), g.print(to_str(g, count.out)))
    return bp


def health_component():
    bp = (Blueprint("BP_RT_HealthComponent", parent="/Script/Engine.ActorComponent")
          .var("Health", "float", 0.0).var("MaxHealth", "float", 100.0, editable=True).var("bDead", "bool", False)
          .dispatcher("OnHealthChanged", [("NewHealth", "float"), ("Delta", "float")]).dispatcher("OnDied"))

    alive = bp.function("IsAlive", outputs=[("bAlive", "bool")], pure=True)
    alive.link(alive.call("KismetMathLibrary.BooleanAND", A=alive.call("KismetMathLibrary.Not_PreBool", A=alive.get("bDead")),
                          B=alive.call("KismetMathLibrary.Greater_DoubleDouble", A=alive.get("Health"), B=0.0)), alive.result["bAlive"])
    alive.chain(alive.entry, alive.result)

    dmg = bp.function("ApplyDamage", inputs=[("Amount", "float")], outputs=[("Applied", "float")], locals=[("Old", "float", 0.0)])
    can = dmg.branch(dmg.call("KismetMathLibrary.BooleanAND", A=dmg.call("self.IsAlive"),
                              B=dmg.call("KismetMathLibrary.Greater_DoubleDouble", A=dmg.entry["Amount"], B=0.0)))
    dmg.chain(dmg.entry, can)
    none = dmg.node("K2Node_FunctionResult")
    dmg.chain(can["else"], none)
    dmg.set(none["Applied"], 0.0)
    new_health = dmg.call("KismetMathLibrary.FClamp", Value=dmg.call("KismetMathLibrary.Subtract_DoubleDouble", A=dmg.get("Health"), B=dmg.entry["Amount"]),
                          Min=0.0, Max=dmg.get("MaxHealth"))
    delta = dmg.call("KismetMathLibrary.Subtract_DoubleDouble", A=dmg.get("Health"), B=dmg.get("Old", local=True))
    died = dmg.branch(dmg.call("KismetMathLibrary.LessEqual_DoubleDouble", A=dmg.get("Health"), B=0.0))
    dmg.chain(can["then"], dmg.set_var("Old", dmg.get("Health"), local=True), dmg.set_var("Health", new_health),
              dmg.call_delegate("OnHealthChanged", NewHealth=dmg.get("Health"), Delta=delta), died)
    dmg.chain(died["then"], dmg.set_var("bDead", True), dmg.call_delegate("OnDied"), dmg.result)
    dmg.link(died["else"], dmg.result["execute"])
    dmg.link(dmg.call("KismetMathLibrary.Subtract_DoubleDouble", A=dmg.get("Old", local=True), B=dmg.get("Health")), dmg.result["Applied"])

    heal = bp.function("Heal", inputs=[("Amount", "float")])
    ok = heal.branch(heal.call("self.IsAlive"))
    healed = heal.call("KismetMathLibrary.FMin", A=heal.call("KismetMathLibrary.Add_DoubleDouble", A=heal.get("Health"), B=heal.entry["Amount"]),
                       B=heal.get("MaxHealth"))
    heal.chain(heal.entry, ok, heal.set_var("Health", healed), heal.call_delegate("OnHealthChanged", NewHealth=heal.get("Health"), Delta=heal.entry["Amount"]))

    g = bp.graph()
    g.chain(g.event("ReceiveBeginPlay", owner="/Script/Engine.ActorComponent"), g.set_var("Health", g.get("MaxHealth")))
    return bp



def pickup():
    health_cls = gen_class(f"{ROOT}/BP_RT_HealthComponent")
    bp = (Blueprint("BP_RT_Pickup", interfaces=[BPI.cls]).component("Sphere", "/Script/Engine.SphereComponent")
          .component("Mesh", "/Script/Engine.StaticMeshComponent", parent="Sphere")
          .var("HealAmount", "float", 25.0, editable=True).var("bCollected", "bool", False)
          .timeline("Bob", 1.0, {"Height": [[0, 0], [0.5, 1], [1, 0]]}, autoplay=True, loop=True))

    collect = bp.function("Collect", inputs=[("Collector", "object:/Script/Engine.Actor")], outputs=[("bOk", "bool")])
    comp = collect.call("Actor.GetComponentByClass", target=collect.entry["Collector"], ComponentClass=health_cls)
    as_health = collect.cast(health_cls, comp)
    first = collect.branch(collect.call("KismetMathLibrary.Not_PreBool", A=collect.get("bCollected")))
    collect.chain(collect.entry, first, as_health)
    fail = collect.node("K2Node_FunctionResult")
    collect.chain(first["else"], fail)
    collect.link(as_health["CastFailed"], fail["execute"])
    collect.set(fail["bOk"], False)
    collect.chain(as_health, collect.call(f"{health_cls}:Heal", target=as_health["$out"], Amount=collect.get("HealAmount")),
                  collect.set_var("bCollected", True), collect.call("Actor.K2_DestroyActor"), collect.result)
    collect.set(collect.result["bOk"], True)

    g = bp.graph()
    tl = g.timeline("Bob")
    loc = g.call("KismetMathLibrary.MakeVector", X=0.0, Y=0.0,
                 Z=g.call("KismetMathLibrary.Lerp", A=0.0, B=20.0, Alpha=tl["Height"]))
    g.chain(tl["Update"], g.call("SceneComponent.K2_SetRelativeLocation", target=g.get("Mesh"), NewLocation=loc))
    overlap = g.bound_event("Sphere", "OnComponentBeginOverlap")
    pawn = g.cast("/Script/Engine.Pawn", overlap["OtherActor"])
    took = g.call("self.Collect", Collector=pawn["$out"])
    g.chain(overlap, pawn, took, g.branch(took["bOk"]))
    interact = g.event("Interact", owner=BPI.cls)
    g.chain(interact, g.call("self.Collect", Collector=interact["Instigator"]))
    label = bp.graph("GetLabel")
    label.chain(label.entry, label.result)
    label.link(label.call("KismetStringLibrary.Concat_StrStr", A="Heal +", B=to_str(label, label.get("HealAmount"), "float")), label.result["Label"])
    return bp



# ---------------------------------------------------------------- conversions

def conversions():
    bp = (Blueprint("BP_RT_Conversions").var("Word", "string", "42").var("Count", "int", 7).var("Small", "byte", 3)
          .var("Precise", "double", 2.25).var("Big", "int64", 9000000000).var("State", f"enum:{E_STATE.obj}", E_STATE.value("Moving"))
          .var("Key", "name", "Alpha"))
    g = bp.graph()
    text = g.call("KismetTextLibrary.Conv_StringToText", InString=g.get("Word"))
    steps = [
        g.print(g.call("KismetTextLibrary.Conv_TextToString", InText=text)),
        g.print(to_str(g, g.call("KismetStringLibrary.Conv_StringToInt", InString=g.get("Word")))),
        g.print(to_str(g, g.call("KismetMathLibrary.Conv_IntToDouble", InInt=g.get("Count")), "float")),
        g.print(to_str(g, g.call("KismetMathLibrary.Conv_ByteToInt", InByte=g.get("Small")))),
        g.print(to_str(g, g.call("KismetMathLibrary.Conv_ByteToInt", InByte=g.get("State")))),
        g.print(to_str(g, g.call("KismetMathLibrary.FTrunc", A=g.get("Precise")))),
        g.print(to_str(g, g.call("KismetMathLibrary.Conv_Int64ToInt", InInt=g.get("Big")))),
        g.print(to_str(g, g.call("KismetMathLibrary.Conv_IntToBool", InInt=g.get("Count")), "bool")),
        g.print(to_str(g, g.call("KismetStringLibrary.Conv_StringToName", InString=g.get("Word")), "name")),
        g.print(g.call("KismetTextLibrary.Conv_TextToString", InText=g.call("KismetTextLibrary.Conv_NameToText", InName=g.get("Key")))),
        # double -> native float parameter, native float return -> double
        g.call("Actor.SetLifeSpan", InLifespan=g.call("KismetMathLibrary.Multiply_DoubleDouble", A=g.get("Precise"), B=2.0)),
        g.print(to_str(g, g.call("Actor.GetLifeSpan"), "float")),
        g.set_var("Small", g.call("KismetMathLibrary.Conv_IntToByte", InInt=g.get("Count"))),
    ]
    to_enum = g.node("K2Node_CastByteToEnum", {"Enum": E_STATE.obj, "bSafe": "True"})
    g.pins(to_enum, {"Byte": g.get("Small")})
    steps.append(g.set_var("State", to_enum.out))
    g.chain(g.event("ReceiveBeginPlay"), *steps)
    return bp


# ---------------------------------------------------------------- blueprint hierarchies

HIER = ROOT + "/Hierarchy"


def hierarchy():
    base = (Blueprint("BP_RTH_Base", folder=HIER).var("Health", "float", 100.0).var("Label", "string", "base").var("bActive", "bool", False)
            .component("Root", "/Script/Engine.SceneComponent")
            .component("Mesh", "/Script/Engine.StaticMeshComponent", parent="Root", bHiddenInGame=True)
            .component("Light", "/Script/Engine.PointLightComponent", parent="Root", Intensity=1234.0))
    f = base.function("Describe", outputs=[("Text", "string")], pure=True)
    f.link(f.call("KismetStringLibrary.Concat_StrStr", A=f.get("Label"), B=to_str(f, f.get("Health"), "float")), f.result["Text"])
    f.chain(f.entry, f.result)
    f = base.function("GetScore", inputs=[("Multiplier", "int")], outputs=[("Score", "int")])
    f.link(f.call("KismetMathLibrary.Multiply_IntInt", A=f.entry["Multiplier"], B=10), f.result["Score"])
    f.chain(f.entry, f.result)
    f = base.function("ApplyHeal", inputs=[("Amount", "float")])
    f.chain(f.entry, f.set_var("Health", f.call("KismetMathLibrary.Add_DoubleDouble", A=f.get("Health"), B=f.entry["Amount"])))
    g = base.graph()
    g.chain(g.event("ReceiveBeginPlay"), g.print(g.call("self.Describe")["Text"]))
    c = base.graph("UserConstructionScript")
    c.chain(c.entry, c.set_var("bActive", True))

    # Overrides an event, a function and the construction script, each calling the parent first (like BP_Spotlight)
    child = (Blueprint("BP_RTH_Child", parent=base.cls, folder=HIER).var("Bonus", "int", 5)
             .component("Extra", "/Script/Engine.SphereComponent", parent="Mesh", SphereRadius=64.0)
             .inherit("Light", Intensity=5000.0).inherit("Mesh", bHiddenInGame=False)
             .defaults({"Health": 250.0, "Label": "child"}))
    f = child.override("GetScore")
    parent_score = f.call_parent("GetScore", base.cls, Multiplier=f.entry["Multiplier"])
    f.chain(f.entry, parent_score, f.result)
    f.link(f.call("KismetMathLibrary.Add_IntInt", A=parent_score["Score"], B=f.get("Bonus")), f.result["Score"])
    g = child.graph()
    heal = g.call("self.ApplyHeal", Amount=g.call("KismetMathLibrary.Conv_IntToDouble", InInt=g.get("Bonus")))
    score = g.call("self.GetScore", Multiplier=2)
    g.chain(g.event("ReceiveBeginPlay"), g.call_parent("ReceiveBeginPlay", base.cls), heal, score, g.print(to_str(g, score["Score"])))
    c = child.graph("UserConstructionScript")
    c.chain(c.entry, c.call_parent("UserConstructionScript", base.cls), c.call("self.ApplyHeal", Amount=1.0), c.set_var("Label", "built"))

    # Two levels down: uses grandparent members and overrides an override
    grand = (Blueprint("BP_RTH_GrandChild", parent=child.cls, folder=HIER)
             .defaults({"Bonus": 9, "bActive": True}).inherit("Extra", SphereRadius=128.0).inherit("Light", Intensity=7000.0))
    f = grand.override("GetScore")
    parent_score = f.call_parent("GetScore", child.cls, Multiplier=f.entry["Multiplier"])
    f.chain(f.entry, parent_score, f.result)
    f.link(f.call("KismetMathLibrary.Multiply_IntInt", A=parent_score["Score"], B=2), f.result["Score"])
    g = grand.graph()
    score = g.call("self.GetScore", Multiplier=3)
    g.chain(g.custom_event("Report"), score, g.print(g.call("self.Describe")["Text"]),
            g.print(to_str(g, g.get("Health"), "float")), g.print(to_str(g, score["Score"])))

    # Another blueprint reaching into the hierarchy: external calls, variable reads and writes, a cast down the chain
    user = Blueprint("BP_RTH_User", folder=HIER).var("Target", f"object:{base.cls}")
    g = user.graph()
    label = g.node("K2Node_VariableSet", {"VariableReference": f'(MemberParent="{base.cls}",MemberName="Label")'})
    g.pins(label, {"self": g.get("Target"), "Label": "renamed"})
    health = g.node("K2Node_VariableGet", {"VariableReference": f'(MemberParent="{base.cls}",MemberName="Health")'})
    g.pins(health, {"self": g.get("Target")})
    cast = g.cast(child.cls, g.get("Target"))
    bonus = g.node("K2Node_VariableGet", {"VariableReference": f'(MemberParent="{child.cls}",MemberName="Bonus")'})
    g.pins(bonus, {"self": cast["$out"]})
    score = g.call(f"{base.cls}:GetScore", target=cast["$out"], Multiplier=4)
    g.chain(g.event("ReceiveBeginPlay"), g.print(g.call(f"{base.cls}:Describe", target=g.get("Target"))["Text"]), label,
            g.print(to_str(g, health["Health"], "float")), cast, score, g.print(to_str(g, score["Score"])), g.print(to_str(g, bonus["Bonus"])))

    # Native parent: overrides native component defaults and attaches to a native component
    pawn = (Blueprint("BP_RTH_Pawn", parent="/Script/Engine.Character", folder=HIER)
            .component("Marker", "/Script/Engine.ArrowComponent", parent="CapsuleComponent", ArrowSize=2.0)
            .defaults({"CapsuleComponent.CapsuleHalfHeight": 120.0, "CharacterMovement.MaxWalkSpeed": 900.0, "BaseEyeHeight": 80.0}))
    g = pawn.graph()
    g.chain(g.event("ReceiveBeginPlay"), g.call("Pawn.SpawnDefaultController"))
    return [base, child, grand, user, pawn]

TESTS = [switch_int, switch_string, switch_enum, select, spawn_actor, create_widget, timeline, delegates, timers,
         interface_impl, structs, containers, text_format, math, loops2, components, custom_events, construction_script,
         local_vars, pure_const, enum_ops, class_defaults, latent2, async_nodes, more_flow, casts2, library_user, widget_graph,
         conversions, hierarchy, subsystems, widget_subsystems, layout_events, layout_bindings, layout_widget, layout_flow, interface_casts, add_component_nodes, layout_tuck, struct_breaks]
COMPLEX = [fibonacci, bubble_sort, inventory, state_machine, nested_functions, health_component, pickup]

if __name__ == "__main__":
    files = {"00_support": support}
    for i, test in enumerate(TESTS + COMPLEX, start=1):
        assets = test()
        files[f"{i:02d}_{test.__name__}"] = assets if isinstance(assets, list) else [assets]
    write(SPECS, files)
    print(f"Wrote {len(files)} spec files to {SPECS}")
