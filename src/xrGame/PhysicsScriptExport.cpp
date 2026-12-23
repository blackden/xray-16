// L4 Lua bindings of the L2 `physics` legacy API (M3.5 #37): moved out of `src/physics/` so the
// physics module does not depend on `scripting`. Class names seen by scripts are unchanged
// (`physics_world`, `physics_shell`, `physics_element`, `physics_joint`, `phcondition_*`,
// `phaction_constforce`, `level.physics_world()`, `level.get/set_ph_time_factor()`).

#include "pch_script.h"

#include "xrPhysics/IPHWorld.h"
#include "xrPhysics/PhysicsCommon.h"
#include "xrPhysics/PhysicsShell.h"
#include "xrPhysics/PHSimpleCalls.h"
#include "physics/HitType.hpp"

#include "xrServerEntities/alife_space.h"
#include "xrScriptEngine/ScriptExporter.hpp"

// physics/HitType.hpp names two ALife hit types by value; keep them in sync with the full enum.
static_assert(xray::physics::hit_type::strike == ALife::eHitTypeStrike);
static_assert(xray::physics::hit_type::explosion == ALife::eHitTypeExplosion);

// Export nodes (xray::script_export) for the physics classes; not anonymous so the inline static
// export node of each struct is always emitted.
namespace xray::physics_script
{
struct PhysicsShellScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct PhysicsElementScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct PhysicsJointScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct PHCallOnStepConditionScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct PHExpireOnStepConditionScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION(PHCallOnStepConditionScriptExport);
};

struct PHConstForceActionScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

struct PHWorldScriptExport
{
    DECLARE_SCRIPT_REGISTER_FUNCTION();
};

// Link anchor: nothing else references this TU, and xrGame is a STATIC library, so ld64 (macOS)
// drops PhysicsScriptExport.cpp.o together with its export nodes ("unregistered class
// P13CPhysicsShell"). xrGameModule::initialize() calls this to force the object into the link.
void LinkScriptExports() {}
} // namespace xray::physics_script

using namespace xray::physics_script;

void PhysicsShellScriptExport::script_register(lua_State* L)
{
    using namespace luabind;

    module(
        L)[class_<CPhysicsShell>("physics_shell")
               .def("apply_force", (void(CPhysicsShell::*)(float, float, float))(&CPhysicsShell::applyForce))
               .def("get_element_by_bone_name",
                    (CPhysicsElement * (CPhysicsShell::*)(LPCSTR))(&CPhysicsShell::get_Element))
               .def("get_element_by_bone_id", (CPhysicsElement * (CPhysicsShell::*)(u16))(&CPhysicsShell::get_Element))
               .def("get_element_by_order",
                    (CPhysicsElement * (CPhysicsShell::*)(u16))(&CPhysicsShell::get_ElementByStoreOrder))
               .def("get_elements_number", &CPhysicsShell::get_ElementsNumber)
               .def("get_joint_by_bone_name", (CPhysicsJoint * (CPhysicsShell::*)(LPCSTR))(&CPhysicsShell::get_Joint))
               .def("get_joint_by_bone_id", (CPhysicsJoint * (CPhysicsShell::*)(u16))(&CPhysicsShell::get_Joint))
               .def("get_joint_by_order", &CPhysicsShell::get_JointByStoreOrder)
               .def("get_joints_number", &CPhysicsShell::get_JointsNumber)
               .def("block_breaking", &CPhysicsShell::BlockBreaking)
               .def("unblock_breaking", &CPhysicsShell::UnblockBreaking)
               .def("is_breaking_blocked", &CPhysicsShell::IsBreakingBlocked)
               .def("is_breakable", &CPhysicsShell::isBreakable)
               .def("get_linear_vel", &CPhysicsShell::get_LinearVel)
               .def("get_angular_vel", &CPhysicsShell::get_AngularVel)];
}

void PhysicsElementScriptExport::script_register(lua_State* L)
{
    using namespace luabind;

    module(L)[class_<CPhysicsElement>("physics_element")
                  .def("apply_force", (void(CPhysicsElement::*)(float, float, float))(&CPhysicsElement::applyForce))
                  .def("is_breakable", &CPhysicsElement::isBreakable)
                  .def("get_linear_vel", &CPhysicsElement::get_LinearVel)
                  .def("get_angular_vel", &CPhysicsElement::get_AngularVel)
                  .def("get_mass", &CPhysicsElement::getMass)
                  .def("get_density", &CPhysicsElement::getDensity)
                  .def("get_volume", &CPhysicsElement::getVolume)
                  .def("fix", &CPhysicsElement::Fix)
                  .def("release_fixed", &CPhysicsElement::ReleaseFixed)
                  .def("is_fixed", &CPhysicsElement::isFixed)
                  .def(
                      "global_transform",
                      +[](const CPhysicsElement* E)
                      {
                          Fmatrix m;
                          E->GetGlobalTransformDynamic(&m);
                          return m;
                      })];
}

void PhysicsJointScriptExport::script_register(lua_State* L)
{
    using namespace luabind;
    using namespace luabind::policy;

    constexpr auto out_value_23 = policy_list<out_value<2>, out_value<3>>();

    module(L)[class_<CPhysicsJoint>("physics_joint")
                  .def("get_bone_id", &CPhysicsJoint::BoneID)
                  .def("get_first_element", &CPhysicsJoint::PFirst_element)
                  .def("get_stcond_element", &CPhysicsJoint::PSecond_element)
                  .def("set_anchor_global",
                       (void(CPhysicsJoint::*)(const float, const float, const float))(&CPhysicsJoint::SetAnchor))
                  .def("set_anchor_vs_first_element", (void(CPhysicsJoint::*)(const float, const float, const float))(
                                                          &CPhysicsJoint::SetAnchorVsFirstElement))
                  .def("set_anchor_vs_second_element", (void(CPhysicsJoint::*)(const float, const float, const float))(
                                                           &CPhysicsJoint::SetAnchorVsSecondElement))
                  .def("get_axes_number", &CPhysicsJoint::GetAxesNumber)
                  .def("set_axis_spring_dumping_factors", &CPhysicsJoint::SetAxisSDfactors)
                  .def("set_joint_spring_dumping_factors", &CPhysicsJoint::SetJointSDfactors)
                  .def("set_axis_dir_global", (void(CPhysicsJoint::*)(const float, const float, const float,
                                                                      const int))(&CPhysicsJoint::SetAxisDir))
                  .def("set_axis_dir_vs_first_element",
                       (void(CPhysicsJoint::*)(const float, const float, const float, const int))(
                           &CPhysicsJoint::SetAxisDirVsFirstElement))
                  .def("set_axis_dir_vs_second_element",
                       (void(CPhysicsJoint::*)(const float, const float, const float, const int))(
                           &CPhysicsJoint::SetAxisDirVsSecondElement))
                  .def("set_limits", &CPhysicsJoint::SetLimits)
                  .def("set_max_force_and_velocity", &CPhysicsJoint::SetForceAndVelocity)
                  .def("get_max_force_and_velocity", &CPhysicsJoint::GetMaxForceAndVelocity, out_value_23)
                  .def("get_axis_angle", &CPhysicsJoint::GetAxisAngle)
                  .def("get_limits", &CPhysicsJoint::GetLimits, out_value_23)
                  .def("get_axis_dir", &CPhysicsJoint::GetAxisDirDynamic)
                  .def("get_anchor", &CPhysicsJoint::GetAnchorDynamic)
                  .def("is_breakable", &CPhysicsJoint::isBreakable)];
}

void PHCallOnStepConditionScriptExport::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)[class_<CPHCallOnStepCondition>("phcondition_callonstep")
                         .def("set_step", &CPHCallOnStepCondition::set_step)
                         .def("set_steps_interval", &CPHCallOnStepCondition::set_steps_interval)
                         .def("set_global_time_ms",
                              (void(CPHCallOnStepCondition::*)(u32))(&CPHCallOnStepCondition::set_global_time))
                         .def("set_global_time_s",
                              (void(CPHCallOnStepCondition::*)(float))(&CPHCallOnStepCondition::set_global_time))
                         .def("set_time_interval_ms",
                              (void(CPHCallOnStepCondition::*)(u32))(&CPHCallOnStepCondition::set_time_interval))
                         .def("set_time_interval_s",
                              (void(CPHCallOnStepCondition::*)(float))(&CPHCallOnStepCondition::set_time_interval))
                         .def(constructor<>())];
}

void PHExpireOnStepConditionScriptExport::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)[class_<CPHExpireOnStepCondition, CPHCallOnStepCondition>("phcondition_expireonstep")
                         .def(constructor<>())];
}

void PHConstForceActionScriptExport::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)[class_<CPHConstForceAction>("phaction_constforce")
                         .def(constructor<CPhysicsShell*, const Fvector&>())];
}

void PHWorldScriptExport::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)[class_<IPHWorld>("physics_world")
                         .def("set_gravity", &IPHWorld::SetGravity)
                         .def("gravity", &IPHWorld::Gravity)
                         .def("add_call", &IPHWorld::AddCall)];

    module(luaState, "level")[def(
                                  "physics_world", +[] { return physics_world(); }),
                              // X-Ray Extensions:
                              def(
                                  "get_ph_time_factor", +[] { return phTimefactor; }),
                              def("set_ph_time_factor", +[](float time_factor) { return phTimefactor = time_factor; })];
}
