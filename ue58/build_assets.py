from pathlib import Path
import json
import hashlib
import runpy
import struct
import unreal

root = Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()))
library = unreal.EditorAssetLibrary
def dds_payload(path):
    with path.open("rb") as stream:
        header = stream.read(128)
        if header[:4] != b"DDS ":
            raise ValueError(f"Invalid DDS export: {path}")
        if header[84:88] == b"DX10":
            stream.read(20)
        return struct.unpack_from("<II", header, 12), max(1, struct.unpack_from("<I", header, 28)[0]), hashlib.file_digest(stream, "sha256").hexdigest()

texture_report = []
for name in ("T_Screen", "T_UI2", "T_TerrainHeight_01", "T_TerrainHeight_02", "T_WaveRamp"):
    meta = json.loads((root / "Textures" / (name + ".json")).read_text(encoding="utf-8"))
    source_dir = root / ("Textures" if meta["format"] in ("PF_B8G8R8A8", "PF_FloatRGBA") else "Textures/EditorSource")
    source = source_dir / (name + ".dds")
    task = unreal.AssetImportTask()
    task.set_editor_property("filename", str(source))
    task.set_editor_property("destination_path", "/Game/OriginalPort/Textures")
    task.set_editor_property("automated", True)
    task.set_editor_property("replace_existing", True)
    task.set_editor_property("save", False)
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    tex = library.load_asset("/Game/OriginalPort/Textures/" + name)
    if not isinstance(tex, unreal.Texture2D):
        raise RuntimeError(f"Texture import failed: {name}, {task.imported_object_paths}")
    # Preserve the exact decoded hardware texels and authored mip chain without BC re-encoding.
    half_float = meta["format"] == "PF_FloatRGBA"
    # RGBA16F has only a linear shader resource view. Preserve the cooked atlas plane.
    tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_HDR if half_float else unreal.TextureCompressionSettings.TC_EDITOR_ICON)
    tex.set_editor_property("srgb", meta["srgb"] and not half_float)
    if meta["source_properties"].get("Filter") == "TF_Bilinear":
        tex.set_editor_property("filter", unreal.TextureFilter.TF_BILINEAR)
    if name == "T_WaveRamp":
        tex.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        tex.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
    tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_LEAVE_EXISTING_MIPS)
    tex.set_editor_property("never_stream", bool(meta["source_properties"].get("NeverStream", False)))
    if not library.save_loaded_asset(tex, only_if_is_dirty=False):
        raise RuntimeError("Texture package save failed: " + name)
    exp = unreal.AssetExportTask()
    exp.object = tex
    exp.exporter = unreal.TextureExporterDDS()
    exp.filename = str(root / "Saved" / (name + "-roundtrip.dds"))
    exp.automated = True
    exp.prompt = False
    exp.replace_identical = True
    if not unreal.Exporter.run_asset_export_task(exp):
        raise RuntimeError("Texture roundtrip export failed: " + name)
    native = dds_payload(Path(exp.filename))
    if native != dds_payload(source):
        raise RuntimeError(f"UE5 texture roundtrip changed dimensions, mips or payload in {name}: {native}")
    texture_report.append({"texture": name, "height": native[0][0], "width": native[0][1],
                           "mips": native[1], "all_mips_sha256": native[2]})
(root / "Verification/TextureRoundTrip/ue58-export.json").write_text(json.dumps(texture_report, indent=2),encoding="utf-8")
runpy.run_path(str(root / "Materials/build_screen.py"), run_name="__main__")
runpy.run_path(str(root / "Materials/build_panels.py"), run_name="__main__")
runpy.run_path(str(root / "Materials/build_panel_variants.py"), run_name="__main__")
runpy.run_path(str(root / "Collections/build_collections.py"), run_name="__main__")
runpy.run_path(str(root / "Materials/build_terrain_functions.py"), run_name="__main__")
runpy.run_path(str(root / "Materials/build_terrain_materials.py"), run_name="__main__")
runpy.run_path(str(root / "Curves/build_curves.py"), run_name="__main__")
runpy.run_path(str(root / "Particles/Tools/ue58_driver_channels.py"), run_name="__main__")
unreal.log("[OriginalPort] Native assets created and saved.")
