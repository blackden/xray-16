# L2 `physics` (M3.5 #37): IPhysics against a fake engine host (no xrEngine / render / sound),
# world create / step / destroy on host frames, PhysicsNetState (de)serialization, HitType values.
xr_add_l0_test(physics_world SOURCES physics_world_test.cpp LIBS xrPhysics LABELS physics LAYER l2)
xr_add_l0_test(physics_character_disable SOURCES physics_character_disable_test.cpp LIBS xrPhysics LABELS physics LAYER l2)
