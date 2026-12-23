#pragma once
class CPhysicsShell;
class IPhysicsShellHolder;
extern CPhysicsShell* actor_camera_shell;
#ifdef DEBUG
extern BOOL dbg_draw_camera_collision;
extern float camera_collision_character_skin_depth;
extern float camera_collision_character_shift_z;
#endif

// M3.5 #37: the camera as physics sees it (no xrEngine CCameraBase in L2). L4 fills it from its
// camera and the device aspect ratio, collide_camera() writes the corrected `position` back.
struct ActorCameraFrame
{
    Fvector position;
    Fvector direction;
    Fvector up;
    Fvector right;
    float fov_deg;
    float aspect;
};

bool test_camera_box(const Fvector& box_size, const Fmatrix& xform, IPhysicsShellHolder* l_actor);
bool test_camera_collide(const ActorCameraFrame& camera, float _viewport_near, IPhysicsShellHolder* l_actor,
                         const Fvector& vPosOffset, float fBoxSizeMod); //--#SM+#--
void collide_camera(ActorCameraFrame& camera, float _viewport_near, IPhysicsShellHolder* l_actor);
