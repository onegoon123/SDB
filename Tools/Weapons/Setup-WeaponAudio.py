"""Create mono combat cues from the imported METALLIC and FreeWeaponSFX packs."""

from array import array
from pathlib import Path
from tempfile import TemporaryDirectory
import wave

import unreal

OUTPUT = "/Game/Weapons/Shared/Audio"
# Extract the strike and its short ring from each long pack effect.
METAL_STRIKES = ((13, 3.205, 3.550), (35, 1.765, 1.995), (49, 3.650, 3.980))


def trim_mono(source_path, output_path, start, end, fade_out):
    with wave.open(str(source_path), "rb") as source:
        rate = source.getframerate()
        if source.getsampwidth() != 2 or source.getnchannels() != 2:
            raise RuntimeError(f"Expected stereo 16-bit PCM: {source_path.name}")
        source.setpos(round(start * rate))
        stereo = array("h", source.readframes(round((end - start) * rate)))

    mono = array("h", ((left + right) // 2 for left, right in zip(stereo[::2], stereo[1::2])))
    peak = max(map(abs, mono))
    if peak == 0:
        raise RuntimeError(f"Silent impact: {source_path.name}")
    for frame, sample in enumerate(mono):
        gain = min(1.0, frame / (rate * .002), (len(mono) - 1 - frame) / (rate * fade_out))
        mono[frame] = round(sample * gain * 24575 / peak)

    with wave.open(str(output_path), "wb") as output:
        output.setparams((1, 2, rate, 0, "NONE", "not compressed"))
        output.writeframes(mono.tobytes())


def create_wave(temp, name, source_asset_path, start, end, fade_out):
    path = f"{OUTPUT}/{name}"
    wave_asset = unreal.load_asset(path) if unreal.EditorAssetLibrary.does_asset_exist(path) else None
    if not wave_asset:
        source = unreal.load_asset(source_asset_path)
        if not source:
            raise RuntimeError(f"Missing sample {source_asset_path}")
        source_path = temp / f"{source.get_name()}.wav"
        output_path = temp / f"{name}.wav"
        export_task = unreal.AssetExportTask()
        export_task.set_editor_properties({
            "object": source, "filename": str(source_path), "exporter": unreal.SoundExporterWAV(),
            "automated": True, "prompt": False,
        })
        if not unreal.Exporter.run_asset_export_task(export_task):
            raise RuntimeError(f"Could not export {source_asset_path}")
        trim_mono(source_path, output_path, start, end, fade_out)

        import_task = unreal.AssetImportTask()
        import_task.set_editor_properties({
            "filename": str(output_path), "destination_path": OUTPUT,
            "automated": True, "save": True,
        })
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([import_task])
        wave_asset = unreal.load_asset(path)

    if not isinstance(wave_asset, unreal.SoundWave):
        raise RuntimeError(f"Missing imported SoundWave {path}")
    duration = wave_asset.get_editor_property("duration")
    if abs(duration - (end - start)) > .003 or wave_asset.get_editor_property("num_channels") != 1:
        raise RuntimeError(f"Unexpected format for {path}")
    unreal.log(f"SDB_WEAPON_AUDIO {path} mono {duration:.3f}s")


if __name__ == "__main__":
    with TemporaryDirectory(prefix="SDBWeaponAudio-") as directory:
        for index, (source_id, start, end) in enumerate(METAL_STRIKES, 1):
            create_wave(Path(directory), f"SW_SDBBulletMetal_{index:02}",
                        f"/Game/Audio/METALLIC/WAVS/METALLIC_{source_id:02}", start, end, .075)
        create_wave(Path(directory), "SW_SDBDryFire",
                    "/Game/Audio/FreeWeaponSFX/Wav/Handgun/Reload/sfx_wpn_hgn_reload_01_slideLock", .142, .230, .020)
