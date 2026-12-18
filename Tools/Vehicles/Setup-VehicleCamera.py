"""Author the project camera manager for smooth vehicle handoffs and orbit input."""
import unreal as u


CORE = "/Game/Core/"
CONTROLLER = CORE + "BP_SDBPlayerController"
CAMERA = CORE + "BP_SDBPlayerCameraManager"
LIBRARY = u.BlueprintEditorLibrary
ASSET = u.EditorAssetLibrary
# Match the default GASP look rates measured in the integration map.
MOUSE_LOOK_SCALE = "2.5"
STICK_YAW_DEGREES_PER_SECOND = "112.5"
STICK_PITCH_DEGREES_PER_SECOND = "87.5"
VEHICLE_YAW_FOLLOW_SPEED = "4.5"
DEFAULT_CHASE_ARM_LENGTH = "550"
CAMERA_DISTANCE = "465"
CHASE_PITCH = "-12"
RETURN_DELAY = "3"
RETURN_SECONDS = "1.2"


class CameraGraph:
    def __init__(self, graph):
        self.editor = u.BlueprintGraphEditor.get_graph_editor(graph)

    @staticmethod
    def connect(source, destination):
        success = (destination.set_pin_value(source) if isinstance(source, str) else
                   source.try_create_connection(destination))
        if not success:
            raise RuntimeError(f"Could not set {destination.get_pin_name()} from {source}")

    def node(self, function, /, **inputs):
        node = self.editor.add_call_function_node("/Script/Engine." + function)
        if not node:
            raise RuntimeError(f"Could not find {function}")
        for pin, val in inputs.items():
            self.connect(val, node.find_input_pin(pin))
        return node

    def read(self, function, result="ReturnValue", /, **inputs):
        return self.node(function, **inputs).find_output_pin(result)

    def math(self, function, **inputs):
        return self.read("KismetMathLibrary." + function, **inputs)

    def member(self, name):
        return self.editor.add_get_member_variable_node(name).find_output_pin(name)

    def chase_setting(self, car, name):
        arm = self.read("Actor.GetComponentByClass", self=car, ComponentClass="/Script/Engine.SpringArmComponent")
        node = self.editor.add_get_member_variable_node(name, "/Script/Engine.SpringArmComponent")
        self.connect(arm, node.find_input_pin("self"))
        return node.find_output_pin(name)

    def assign(self, execute, name, value):
        node = self.editor.add_set_member_variable_node(name)
        self.connect(execute, node.find_execute_pin())
        self.connect(value, node.find_input_pin(name))
        return node.find_output_pin("then")

    def branch(self, execute, condition):
        node = self.editor.add_branch_node()
        self.connect(execute, node.find_execute_pin())
        self.connect(condition, node.find_input_pin("Condition"))
        return node.find_output_pin("then"), node.find_output_pin("else")

    def result(self, execute, view=None):
        node = self.editor.add_return_node()
        self.connect(execute, node.find_execute_pin())
        self.connect("true" if view else "false", node.find_input_pin("ReturnValue"))
        if view:
            for pin, val in zip(("NewCameraLocation", "NewCameraRotation", "NewCameraFOV"), view):
                self.connect(val, node.find_input_pin(pin))


def snapshot(g, execute):
    """Keep the outgoing view fixed while Unreal blends to the other target."""
    for field, getter in (("OutgoingLocation", "GetCameraLocation"), ("OutgoingRotation", "GetCameraRotation"),
                          ("OutgoingFOV", "GetFOVAngle")):
        execute = g.assign(execute, field, g.read("PlayerCameraManager." + getter))
    return execute


def outgoing_view(g):
    return tuple(g.member(name) for name in ("OutgoingLocation", "OutgoingRotation", "OutgoingFOV"))


def pivot_for(g, car):
    location = g.read("Actor.K2_GetActorLocation", self=car)
    height = g.math("MakeVector", Z=g.member("VehiclePivotHeight"))
    height = g.math("Add_VectorVector", A=height, B=g.chase_setting(car, "TargetOffset"))
    return g.math("Add_VectorVector", A=location, B=height)


def car_yaw(g, car):
    rotation = g.read("Actor.K2_GetActorRotation", self=car)
    return g.read("KismetMathLibrary.BreakRotator", "Yaw", InRot=rotation)


def seed_orbit(g, execute, car):
    execute = snapshot(g, execute)
    rotation = g.node("KismetMathLibrary.BreakRotator", InRot=g.member("OutgoingRotation"))
    heading = car_yaw(g, car)
    yaw = g.math("NormalizeAxis", Angle=g.math("Subtract_DoubleDouble", A=rotation.find_output_pin("Yaw"), B=heading))
    pitch = g.math("FClamp", Value=rotation.find_output_pin("Pitch"), Min="-55", Max="5")
    for name, value in (("TrackedVehicle", car), ("LeavingVehicle", "false"), ("OrbitYaw", yaw),
                        ("OrbitPitch", pitch), ("SmoothedVehiclePivot", pivot_for(g, car)),
                        ("SmoothedVehicleHeading", g.math("MakeRotator", Yaw=heading))):
        execute = g.assign(execute, name, value)
    return remember_view(g, execute)


def remember_view(g, execute):
    # Store vehicle-relative angles so a turn during the delay cannot invalidate the target.
    execute = g.assign(execute, "LastVehicleLookTime", g.read("GameplayStatics.GetTimeSeconds"))
    execute = g.assign(execute, "ManualOrbitYaw", g.member("OrbitYaw"))
    return g.assign(execute, "ManualOrbitPitch", g.member("OrbitPitch"))


def return_to_chase(g, execute, active):
    manual, idle = g.branch(execute, active)
    manual = remember_view(g, manual)
    elapsed = g.math("Subtract_DoubleDouble", A=g.read("GameplayStatics.GetTimeSeconds"), B=g.member("LastVehicleLookTime"))
    elapsed = g.math("Subtract_DoubleDouble", A=elapsed, B=g.member("VehicleReturnDelay"))
    returning, holding = g.branch(idle, g.math("Greater_DoubleDouble", A=elapsed, B="0"))
    duration = g.math("FMax", A=g.member("VehicleReturnSeconds"), B="0.01")
    alpha = g.math("FClamp", Value=g.math("Divide_DoubleDouble", A=elapsed, B=duration), Min="0", Max="1")
    for name, target in (("OrbitYaw", "0"), ("OrbitPitch", g.member("VehicleChasePitch"))):
        angle = g.math("FInterpEaseInOut", A=g.member("Manual" + name), B=target, Alpha=alpha, Exponent="2")
        returning = g.assign(returning, name, angle)
    return manual, holding, returning


def calculate_orbit(g, execute, car, controller):
    controller_mouse = g.node("PlayerController.GetInputMouseDelta", self=controller)
    controller_stick = g.node("PlayerController.GetInputAnalogStickState", self=controller, WhichStick="CAS_RightStick")
    delta_seconds = g.read("GameplayStatics.GetWorldDeltaSeconds")
    look_step = g.math("FClamp", Value=delta_seconds, Min="0", Max="0.05")
    # Respect the existing aim camera while the player holds a stationary sight line.
    weapons = g.read("Actor.GetComponentByClass", self=controller, ComponentClass="/Script/SDB.SDBWeaponComponent")
    aim = g.editor.add_call_function_node("/Script/SDB.SDBWeaponComponent.IsAiming")
    g.connect(weapons, aim.find_input_pin("self"))
    active = aim.find_output_pin("ReturnValue")
    for axis, name, stick_speed in (("X", "OrbitYaw", STICK_YAW_DEGREES_PER_SECOND),
                                   ("Y", "OrbitPitch", STICK_PITCH_DEGREES_PER_SECOND)):
        mouse = g.math("Multiply_DoubleDouble", A=controller_mouse.find_output_pin("Delta" + axis), B=MOUSE_LOOK_SCALE)
        stick = g.math("FClamp", Value=controller_stick.find_output_pin("Stick" + axis), Min="-1", Max="1")
        # The controller already applies its axis dead zone. Ignore residual stick noise.
        stick_active = g.math("Greater_DoubleDouble", A=g.math("Abs", A=stick), B="0.02")
        stick = g.math("SelectFloat", A=stick, B="0", bPickA=stick_active)
        mouse_active = g.math("Greater_DoubleDouble", A=g.math("Abs", A=mouse), B="0")
        active = g.math("BooleanOR", A=active, B=g.math("BooleanOR", A=mouse_active, B=stick_active))
        stick = g.math("Multiply_DoubleDouble", A=stick, B=stick_speed)
        stick = g.math("Multiply_DoubleDouble", A=stick, B=look_step)
        offset = g.math("Add_DoubleDouble", A=mouse, B=stick)
        angle = g.math("Add_DoubleDouble", A=g.member(name), B=offset)
        angle = (g.math("NormalizeAxis", Angle=angle) if axis == "X" else
                 g.math("FClamp", Value=angle, Min="-55", Max="5"))
        execute = g.assign(execute, name, angle)

    manual, holding, returning = return_to_chase(g, execute, active)
    pivot = g.math("VInterpTo", Current=g.member("SmoothedVehiclePivot"), Target=pivot_for(g, car),
                   DeltaTime=delta_seconds, InterpSpeed="12")
    execute = g.assign(manual, "SmoothedVehiclePivot", pivot)
    for path in (holding, returning):
        g.connect(path, execute.get_owning_node().find_execute_pin())
    # Lag the chassis heading along the shortest arc, then apply manual look at full speed.
    heading = g.math("MakeRotator", Yaw=car_yaw(g, car))
    smoothed_heading = g.math("RInterpTo", Current=g.member("SmoothedVehicleHeading"), Target=heading,
                              DeltaTime=delta_seconds, InterpSpeed=g.member("VehicleYawFollowSpeed"))
    execute = g.assign(execute, "SmoothedVehicleHeading", smoothed_heading)
    follow_yaw = g.read("KismetMathLibrary.BreakRotator", "Yaw", InRot=g.member("SmoothedVehicleHeading"))
    yaw = g.math("Add_DoubleDouble", A=follow_yaw, B=g.member("OrbitYaw"))
    rotation = g.math("MakeRotator", Pitch=g.member("OrbitPitch"), Yaw=yaw)
    direction = g.math("GetForwardVector", InRot=rotation)
    distance_offset = g.math("Subtract_DoubleDouble", A=g.chase_setting(car, "TargetArmLength"),
                             B=DEFAULT_CHASE_ARM_LENGTH)
    distance = g.math("Add_DoubleDouble", A=g.member("VehicleCameraDistance"), B=distance_offset)
    distance = g.math("Multiply_DoubleDouble", A=distance, B="-1")
    offset = g.math("Multiply_VectorFloat", A=direction, B=distance)
    pivot = g.member("SmoothedVehiclePivot")
    proposed = g.math("Add_VectorVector", A=pivot, B=offset)

    # The car's chassis would hit a camera sweep that starts within the car.
    # GASP capsules and character meshes already ignore the Camera channel.
    actors = LIBRARY.get_array_type(LIBRARY.get_object_reference_type(u.Actor.static_class()))
    g.editor.add_local_variable("TraceIgnoredActors", actors)
    ignored = g.editor.add_get_local_variable_node("TraceIgnoredActors").find_output_pin("TraceIgnoredActors")
    add = g.node("KismetArrayLibrary.Array_Add", TargetArray=ignored, NewItem=car)
    g.connect(execute, add.find_execute_pin())
    trace = g.node("KismetSystemLibrary.SphereTraceSingle", Start=pivot, End=proposed, Radius="14",
                   TraceChannel="TraceTypeQuery2", ActorsToIgnore=ignored, bIgnoreSelf="true")
    g.connect(add.find_output_pin("then"), trace.find_execute_pin())
    hit_location = g.read("GameplayStatics.BreakHitResult", "Location", Hit=trace.find_output_pin("OutHit"))
    location = g.math("SelectVector", A=hit_location, B=proposed, bPickA=trace.find_output_pin("ReturnValue"))
    g.result(trace.find_output_pin("then"), (location, rotation, g.member("VehicleCameraFOV")))


def build_graph(blueprint):
    override = LIBRARY.add_function_override(blueprint, "BlueprintUpdateCamera")
    if not override:
        raise RuntimeError("Could not override BlueprintUpdateCamera")
    g = CameraGraph(override)
    g.editor.remove_nodes([node for node in g.editor.list_all_nodes()
                           if node.get_class().get_name() != "K2Node_FunctionEntry"])
    g.editor.remove_local_variable("TraceIgnoredActors")
    actor = LIBRARY.get_object_reference_type(u.Actor.static_class())
    flag = LIBRARY.get_basic_type_by_name("bool")
    real = LIBRARY.get_basic_type_by_name("real")
    vector = LIBRARY.get_struct_type(u.Vector.static_struct())
    rotator = LIBRARY.get_struct_type(u.Rotator.static_struct())
    current_names = set(map(str, LIBRARY.list_member_variable_names(blueprint, False)))
    for name, pin_type, default in (
            ("TrackedVehicle", actor, ""), ("LeavingVehicle", flag, "false"),
            ("OutgoingLocation", vector, ""), ("OutgoingRotation", rotator, ""), ("OutgoingFOV", real, ""),
            ("OrbitYaw", real, ""), ("OrbitPitch", real, ""), ("SmoothedVehiclePivot", vector, ""),
            ("SmoothedVehicleHeading", rotator, ""), ("VehicleYawFollowSpeed", real, VEHICLE_YAW_FOLLOW_SPEED),
            ("LastVehicleLookTime", real, ""), ("ManualOrbitYaw", real, ""), ("ManualOrbitPitch", real, ""),
            ("VehicleReturnDelay", real, RETURN_DELAY), ("VehicleReturnSeconds", real, RETURN_SECONDS),
            ("VehicleChasePitch", real, CHASE_PITCH),
            ("VehiclePivotHeight", real, "145"), ("VehicleCameraDistance", real, CAMERA_DISTANCE),
            ("VehicleCameraFOV", real, "85")):
        if name not in current_names and not g.editor.add_member_variable(name, pin_type, default):
            raise RuntimeError(f"Could not create camera variable {name}")

    entry = g.editor.find_graph_entry_pin()
    camera_target = entry.get_owning_node().find_output_pin("CameraTarget")
    controller = g.read("PlayerCameraManager.GetOwningPlayerController")
    view_target = g.read("Controller.GetViewTarget", self=controller)
    view_class = g.read("GameplayStatics.GetObjectClass", Object=view_target)
    vehicle_view = g.math("ClassIsChildOf", TestClass=view_class, ParentClass="/Script/SDB.SDBDrivableVehicle")
    going_to_vehicle, on_foot = g.branch(entry, vehicle_view)

    returning_from_vehicle = g.math("EqualEqual_ObjectObject", A=camera_target, B=g.member("TrackedVehicle"))
    valid_target = g.read("KismetSystemLibrary.IsValid", Object=camera_target)
    needs_exit_blend = g.math("BooleanAND", A=returning_from_vehicle, B=valid_target)
    exiting, native_view = g.branch(on_foot, needs_exit_blend)
    g.result(native_view)
    already_leaving, start_exit = g.branch(exiting, g.member("LeavingVehicle"))
    start_exit = g.assign(snapshot(g, start_exit), "LeavingVehicle", "true")
    g.result(already_leaving, outgoing_view(g))
    g.result(start_exit, outgoing_view(g))

    new_vehicle = g.math("NotEqual_ObjectObject", A=view_target, B=g.member("TrackedVehicle"))
    start_entry, continue_entry = g.branch(going_to_vehicle, g.math("BooleanOR", A=new_vehicle, B=g.member("LeavingVehicle")))
    start_entry = seed_orbit(g, start_entry, view_target)
    is_incoming_view = g.math("EqualEqual_ObjectObject", A=camera_target, B=view_target)
    # Both execution paths converge. The engine asks for the old and new views
    # while a blend is in progress, so orbit input is sampled only for the car.
    orbit, departure = g.branch(continue_entry, is_incoming_view)
    branch = orbit.get_owning_node()
    g.connect(start_entry, branch.find_execute_pin())
    g.result(departure, outgoing_view(g))
    calculate_orbit(g, orbit, view_target, controller)


def save(blueprint):
    if not ASSET.save_loaded_asset(blueprint, False):
        raise RuntimeError(f"Could not save {blueprint.get_path_name()}")


def setup():
    if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world():
        raise RuntimeError("Stop PIE before editing the vehicle camera")
    if any(package.get_name() == CAMERA for package in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()):
        raise RuntimeError("Save pending edits to the camera Blueprint before regenerating its graph")
    camera = u.load_asset(CAMERA) if ASSET.does_asset_exist(CAMERA) else LIBRARY.create_blueprint_asset_with_parent(
        CAMERA, u.PlayerCameraManager.static_class())
    if not camera:
        raise RuntimeError("Could not create the project player camera manager")
    build_graph(camera)
    if not LIBRARY.compile_blueprint(camera):
        raise RuntimeError("Could not compile the vehicle camera graph")
    # Existing Blueprints retain the old class default when their graph is regenerated.
    defaults = u.get_default_object(camera.generated_class())
    if defaults.get_editor_property("VehicleCameraDistance") == 540.0:
        defaults.modify()
        defaults.set_editor_property("VehicleCameraDistance", float(CAMERA_DISTANCE))
    save(camera)
    controller = u.get_default_object(ASSET.load_blueprint_class(CONTROLLER))
    camera_class = ASSET.load_blueprint_class(CAMERA)
    if controller.get_editor_property("player_camera_manager_class") != camera_class:
        controller_blueprint = u.load_asset(CONTROLLER)
        controller.modify()
        controller.set_editor_property("player_camera_manager_class", camera_class)
        save(controller_blueprint)
    u.log("SDB_VEHICLE_CAMERA_SAVED")


if __name__ == "__main__":
    setup()
