"""
Creates /Game/Maps/L_Dev: the small flat Milestone 0 test map (ground, sun, sky, 4 player starts).
Re-running it rebuilds the map from scratch. Run with the editor CLOSED:

    Scripts/BuildDevMap.ps1

or from an open editor's Python console:  py "<project>/Scripts/BuildDevMap.py"
"""
import unreal

MAP_PATH = "/Game/Maps/L_Dev"
GROUND_SIZE_M = 200.0  # one flat 200 m square; zones arrive in Milestone 1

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


# Ground: the engine plane is 100 x 100 units (1 m).
ground = spawn(unreal.StaticMeshActor, unreal.Vector(0, 0, 0), label="Ground")
ground.static_mesh_component.set_static_mesh(unreal.load_asset("/Engine/BasicShapes/Plane.Plane"))
ground.set_actor_scale3d(unreal.Vector(GROUND_SIZE_M, GROUND_SIZE_M, 1.0))
ground.static_mesh_component.set_collision_profile_name("BlockAll")

# A few boxes so movement is easy to see against the ground.
cube = unreal.load_asset("/Engine/BasicShapes/Cube.Cube")
for i, (x, y) in enumerate([(1500, 0), (-1500, 0), (0, 1500), (0, -1500)]):
    box = spawn(unreal.StaticMeshActor, unreal.Vector(x, y, 100), label="Marker_%d" % i)
    box.static_mesh_component.set_static_mesh(cube)
    box.set_actor_scale3d(unreal.Vector(2, 2, 2))

# Light and sky (the Ringed Sun comes in a later milestone).
sun = spawn(unreal.DirectionalLight, unreal.Vector(0, 0, 1000), unreal.Rotator(0, -35, 30), label="Sun")
sun.light_component.set_editor_property("atmosphere_sun_light", True)
spawn(unreal.SkyAtmosphere, unreal.Vector(0, 0, 0), label="SkyAtmosphere")
sky_light = spawn(unreal.SkyLight, unreal.Vector(0, 0, 500), label="SkyLight")
sky_light.light_component.set_editor_property("real_time_capture", True)
spawn(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0), label="Fog")

# Four player starts in a ring, facing the centre.
for i, (x, y, yaw) in enumerate([(600, 0, 180), (-600, 0, 0), (0, 600, -90), (0, -600, 90)]):
    spawn(unreal.PlayerStart, unreal.Vector(x, y, 120), unreal.Rotator(0, 0, yaw), label="PlayerStart_%d" % i)

if not level_subsystem.save_current_level():
    raise RuntimeError("Could not save " + MAP_PATH)
unreal.log("BuildDevMap: saved " + MAP_PATH)
