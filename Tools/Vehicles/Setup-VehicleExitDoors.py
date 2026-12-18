"""Fit the existing walk-out door curves to the corresponding entry opening angles."""

import json
import runpy
from pathlib import Path

import unreal as u


TOOLS = Path(__file__).resolve().parent
BOARDING = runpy.run_path(str(TOOLS / "Setup-VehicleBoardingClearance.py"))
MEASURE = BOARDING["MEASURE"]
ANIM = u.AnimationLibrary
ASSETS = u.EditorAssetLibrary
TAG = "SDBWalkOutDoorProfile"
DEFAULT_TIMING = (0.065, 0.21, 0.63, 0.88)
TIMINGS = {
    ("SportsCar", "passenger"): (0.065, 0.21, 0.56, 0.81),
    ("Hatchback", "passenger"): (0.065, 0.21, 0.56, 0.81),
    ("CityBus", "driver"): (0.12, 0.21, 0.63, 0.88),
    ("CityBus", "passenger"): (0.12, 0.21, 0.63, 0.88),
}


def fit_walk_out_curve(clip, curve, profile):
    fingerprint = json.dumps(profile, separators=(",", ":"))
    if ASSETS.get_metadata_tag(clip, TAG) == fingerprint:
        return

    count = clip.get_editor_property("data_model_interface").get_number_of_keys()
    duration = clip.get_play_length()
    times = [duration * index / (count - 1) for index in range(count)]
    values = [BOARDING["door_angle"](min(ANIM.get_float_value_at_time(clip, curve, time), profile[-1]),
                                      index / (count - 1), profile)
              for index, time in enumerate(times)]
    values[0] = values[-1] = 0.0
    controller = clip.get_editor_property("controller")
    clip.modify()
    controller.open_bracket("Match the walk-out door to the boarding angle", False)
    try:
        BOARDING["replace_door_keys"](clip, curve, times, values)
    finally:
        controller.close_bracket(False)
    ASSETS.set_metadata_tag(clip, TAG, fingerprint)
    if not ASSETS.save_loaded_asset(clip, False):
        raise RuntimeError(f"Could not save {clip.get_name()}")


def setup():
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    level = u.get_editor_subsystem(u.LevelEditorSubsystem)
    world = editor.get_editor_world()
    if level.is_in_play_in_editor() or not world or world.get_path_name().split(".", 1)[0] != "/Game/Maps/L_SDB_Integration":
        raise RuntimeError("Open the integration map and stop PIE before fitting the walk-out doors.")

    dirty = {pkg.get_name() for pkg in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    work = []
    paths = set()
    for car in u.GameplayStatics.get_all_actors_of_class(world, u.SDBDrivableVehicle):
        tag, = [str(tag) for tag in car.tags if str(tag).startswith("SDB.Drivable")]
        name = tag.removeprefix("SDB.Drivable")
        for side, prefix in (("driver", ""), ("passenger", "passenger_")):
            curve = MEASURE["CURVES"][int(name == "CityBus" or side == "passenger")]
            entry = car.get_editor_property(prefix + "enter_animation")
            clip = car.get_editor_property(prefix + "exit_animation")
            path = clip.get_path_name().split(".", 1)[0]
            if path in paths or path in dirty:
                raise RuntimeError(f"Expected a unique, saved walk-out clip for {name} {side}: {path}")
            paths.add(path)
            opening = round(MEASURE["door_curve_peak"](entry, curve), 2)
            if opening <= 0.0:
                raise RuntimeError(f"Missing entry door motion for {name} {side}")
            profile = (*TIMINGS.get((name, side), DEFAULT_TIMING), opening)
            work.append((clip, curve, profile))

    for clip, curve, profile in work:
        fit_walk_out_curve(clip, curve, profile)
    u.log(f"SDB_WALK_OUT_DOORS_SAVED: {len(work)} clips")


if __name__ == "__main__":
    setup()
