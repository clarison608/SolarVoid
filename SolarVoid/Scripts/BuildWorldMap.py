"""
Creates /Game/Maps/L_World: the Milestone 1 zone world. It holds only light, sky and fog; the server
spawns and generates the zones at runtime from Data/zone_profiles.json (no saved terrain).
Re-running it rebuilds the map from scratch. Run with the editor CLOSED:

    Scripts/BuildWorldMap.ps1
"""
import unreal

MAP_PATH = "/Game/Maps/L_World"

level_subsystem = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actor_subsystem = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
asset_lib = unreal.EditorAssetLibrary

if asset_lib.does_asset_exist(MAP_PATH):
    asset_lib.delete_asset(MAP_PATH)

if not level_subsystem.new_level(MAP_PATH):
    raise RuntimeError("Could not create " + MAP_PATH)


def spawn(actor_class, location, rotation=unreal.Rotator(0, 0, 0), label=None):
    actor = actor_subsystem.spawn_actor_from_class(actor_class, location, rotation)
    if label:
        actor.set_actor_label(label)
    return actor


# The sun is turned by the global day/night clock at runtime, so it must be movable.
# unreal.Rotator takes (roll, pitch, yaw).
sun = spawn(unreal.DirectionalLight, unreal.Vector(0, 0, 10000), unreal.Rotator(0, -35, 30), label="Sun")
sun.light_component.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
sun.light_component.set_editor_property("atmosphere_sun_light", True)
spawn(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0), label="SkyAtmosphere")
sky_light = spawn(unreal.SkyLight, unreal.Vector(0, 0, 5000), label="SkyLight")
sky_light.light_component.set_editor_property("mobility", unreal.ComponentMobility.MOVABLE)
sky_light.light_component.set_editor_property("real_time_capture", True)
spawn(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0), label="Fog")

# Fallback start only: in this map the server spawns players on open ground in a Fresh zone.
spawn(unreal.PlayerStart, unreal.Vector(64000, 64000, 5000), unreal.Rotator(0, 0, 0), label="PlayerStart_Fallback")

if not level_subsystem.save_current_level():
    raise RuntimeError("Could not save " + MAP_PATH)
unreal.log("BuildWorldMap: saved " + MAP_PATH)
