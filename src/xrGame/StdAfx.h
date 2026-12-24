#pragma once
// XXX: Identify what parts of xrGame requires only "core", ui, ai, and finally script.
// Split up source (PCH-wise) accordingly.
// This will likely for a long time be WIP.

#include "Common/Common.hpp"

#include "xrCore/xrCore.h"
#include "vfs/vfs.h" // M2.2 #24: no longer pulled in by xrCore.h
#include "xrCore/_std_extensions.h"
#include "xrCore/FS.h"
#ifndef NO_XRLOG
#include "xrCore/log.h"
#endif
#include "cdb/xrXRC.h"
#include "xrSound/Sound.h"
#include "xrEngine/Engine.h"
#include "xrEngine/EngineRuntime.hpp"
#include "xrEngine/defines.h"
#include "xrEngine/device.h"
// Were reached through xrEngine/xr_object.h and IGame_Persistent.h before M3.7 #39.
#include "game_object_space.h"
#include "alife_space.h"
#include "xrServer_Space.h"
#include "gametype_chooser.h"
// xrEngine src file count is ~1100.
// Comments following individual includes refers to number of times they are included in xrEngine as a whole.
// #include <assert.h> // ~440 - but it has no include guard! Perhaps that's intentional?
#include <math.h>
#include <queue>                                   // ~360
#include "smart_cast.h"                            // a lot
#include "xrScriptEngine/script_space_forward.hpp" // ~765 // XXX: See to it this goes to pch_script
#include "Common/LevelStructure.hpp"               // ~730
#include "xrCommon/misc_math_types.h"              // ~770
#include "xrEngine/ISheduled.h"                    // ~740
#include "cdb/ISpatial.h"                          // ~700
#include "xrCore/xrPool.h"                         // ~700
#include "xrEngine/ICollidable.h"                  // ~700
#include "xrEngine/IObjectPhysicsCollision.h"      // ~700
#include "xrEngine/IRenderable.h"                  // ~700
#include "xrEngine/xr_object.h"                    // ~700
#include "xrEngine/PS_instance.h"                  // ~650
#include "xrPhysics/IPhysicsShellHolder.h"         // ~640
#include "Level.h"                                 // ~550
#include "Common/GUID.hpp"                         // ~530
#include "Common/object_broker.h"                  // ~500
#include "Common/object_cloner.h"                  // ~500
#include "Common/object_comparer.h"                // ~500
#include "Common/object_destroyer.h"               // ~500
#include "Common/object_loader.h"                  // ~500
#include "Common/object_saver.h"                   // ~500
#include "Include/xrRender/animation_blend.h"      // ~500
#include "Include/xrRender/animation_motion.h"     // ~500
#include "Include/xrRender/Kinematics.h"           // ~360
#include "Include/xrRender/KinematicsAnimated.h"   // ~500
#include "Include/xrRender/RenderVisual.h"         // ~370
#include "Include/xrRender/UIRender.h"             // ~450
#include "Include/xrRender/UIShader.h"             // ~490
#include "xrCore/_plane2.h"                        // ~450
#include "xrAICore/AISpaceBase.hpp"                // ~650
#include "xrAICore/Navigation/game_graph.h"        // ~600
#include "xrPhysics/xrPhysics.h"                   // ~400
#include "xrServer_Objects.h"                      // ~500
#include "xrServer_Objects_ALife.h"                // ~500
#include "xrServer_Objects_ALife_Items.h"          // ~500
#include "Entity.h"                                // ~490
#include "damage_manager.h"                        // ~490
#include "EntityCondition.h"                       // ~490
#include "xrUICore/ui_defs.h"                      // ~450
#include "entity_alive.h"                          // ~430
#include "xrCore/XML/XMLDocument.hpp"              // ~400
#include "xrEngine/Feel_Sound.h"                   // ~400
#include "xrAICore/Navigation/graph_edge.h"        // ~380
#include "xrAICore/Navigation/graph_abstract.h"    // ~380
#include "loki/EmptyType.h"                        // ~380
#include "loki/NullType.h"                         // only ~50, so small it's OK.
#include "xrPhysics/PhysicsShell.h"                // ~350
#include "ShapeData.h"                             // ~330
#include "specific_character.h"                    // ~330
#include "shared_data.h"                           // ~330
#include "xml_str_id_loader.h"                     // ~330
#include "character_info.h"                        // ~320
#include "ai_sounds.h"                             // ~320
#include "attachment_owner.h"                      // ~320
#include "step_manager.h"                          // ~370
#include "physic_item.h"                           // ~330
#include "pda_space.h"                             // ~330
#include "PhraseDialogManager.h"                   // ~300
#include "script_entity.h"                         // ~290
#include "xrEngine/Feel_Vision.h"                  // ~270
#include "CustomMonster.h"                         // ~265
#include "xrUICore/ui_base.h"                      // ~260
#include "xrPhysics/MathUtils.h"                   // ~260
#include "WeaponAmmo.h"                            // ~250
#include "xrEngine/GameFont.h"                     // ~250
#include "detail_path_manager.h"                   // ~120 + 120 for its inlines
#include "xrPhysics/MovementBoxDynamicActivate.h"  // ~240
#include "xrPhysics/PHItemList.h"
#include "xrUICore/EditBox/UIEditBox.h"
#include "xrUICore/Windows/UIWindow.h"      // ~225
#include "xrUICore/UIMessages.h"            // ~225  one single enum
#include "xrScriptEngine/Functor.hpp"       // ~225 // XXX: See to it this goes to pch_script
#include "fire_disp_controller.h"           // ~220
#include "Actor.h"                          // ~220
#include "xrEngine/CameraDefs.h"            // ~210
#include "xrEngine/CameraManager.h"         // ~190
#include "xrCore/PostProcess/PPInfo.hpp"    // ~190
#include "xrScriptEngine/script_engine.hpp" // only ~200, VERY heavy! // XXX: See to it this goes to pch_script
#include "xrCore/_fbox2.h"                  // ~155
#include "xrCore/_vector3d_ext.h"
#include "xrCore/buffer_vector.h"
#include "xrCore/Crypto/xr_dsa_signer.h"         // ~70, very heavy to compile
#include "xrCore/Crypto/xr_dsa_verifyer.h"       // ~70, very heavy to compile
#include "restriction_space.h"                   // only ~110, so small it's worth it
#include "xrAICore/Components/condition_state.h" // only ~100, but it includes more
// #include "xrCore/dump_string.h" // ~260
// #include "math/Random32.hpp" // ~220
// #include "xrEngine/LightAnimLibrary.h" // ~200
#include "xrUICore/Cursor/UICursor.h"
#include "UIDialogHolder.h"               // ~135, somewhat heavy to compile
#include "xrUICore/Static/UIStaticItem.h" // ~190, and quite heavy to compile
#include "ui/Restrictions.h"
#include "xrUICore/InteractiveBackground/UI_IB_Static.h" // ~60, very heavy to compile
#include "xrUICore/Buttons/UI3tButton.h"                 // ~60, very heavy to compile
#include "ui/UIActorMenu.h"
#include "xrUICore/Buttons/UIButton.h" // ~80, very heavy to compile
#include "ui/UICellItem.h"
#include "xrUICore/EditBox/UICustomEdit.h"
#include "ui/UIDialogWnd.h" // ~100
#include "ui/UIDragDropListEx.h"
#include "xrUICore/Windows/UIFrameWindow.h"
#include "xrUICore/Hint/UIHint.h"
#include "ui/UIInventoryUtilities.h"
#include "xrUICore/Static/UILanimController.h" // ~190
#include "xrUICore/Lines/UILine.h"             // ~190
#include "xrUICore/Lines/UILines.h"            // ~190
#include "xrUICore/ListBox/UIListBox.h"
#include "xrUICore/Options/UIOptionsItem.h" // ~60, somewhat heavy to compile
// #include "xrUICore/Options/UIOptionsManager.h" // ~60, somewhat heavy to compile
#include "xrUICore/ProgressBar/UIProgressBar.h" // ~23, very heavy to compile
#include "xrUICore/ScrollView/UIScrollView.h"   // ~70, quite heavy to compile
#include "xrUICore/Static/UIStatic.h"           // ~190
#include "xrUICore/Lines/UISubLine.h"           // ~190
#include "xrUICore/Callbacks/UIWndCallback.h"   // 135, somewhat heavy to compile
#include "ui/UIXmlInit.h"                       // ~105, somewhat heavy to compile
#include "smart_cover.h"                        // ~30, VERY heavy to compile
#include "team_hierarchy_holder.h"              // ~35, but quite heavy to compile
#include "Tracer.h"                             // ~60, somewhat heavy to compile
// #include "xrCore/_fbox2.h" // ~155
#include "xr_time.h"                         // only ~125, includes "alife_space.h" !
#include "alife_movement_manager_holder.h"   // only ~120, small and self-contained
#include "xrServer_Objects_ALife_Monsters.h" // only ~120, very heavy to compile
#include "clsid_game.h"                      // only ~20, only macros
// #include "xrServerEntities/xrServer_Objects_ALife_Monsters.h" // ~120
#include "xrPhysics/PHUpdateObject.h" // ~95 - includes PHItemList.h
// #include "xrPhysics/PHItemList.h" // ~110 - template class, so better include in pch
#include "Weapon.h"                           // ~125, VERY heavy to compile
#include "xrEngine/StringTable/StringTable.h" // ~100, somewhat heavy to compile
#include "WeaponMagazined.h"                  // ~70, VERY heavy to compile
#include "visual_memory_manager.h"            // only ~40, quite heavy to compile
#include "xrNetServer/NET_Messages.h"         // only ~60, depends on dplay macros
#include "xrPhysics/DamageSource.h"           // only ~65, very small
#include "xrPhysics/debug_output.h"           // only ~60, quite heavy to compile
#include "alife_monster_brain.h"              // only ~30, very heavy to compile
#include "object_factory.h"                   // only ~15, very heavy to compile
#include "xrServer_Objects_ALife_All.h"       // only ~25, very heavy to compile
#include "xrServer_script_macroses.h"         // only ~13, very heavy to compile
#include "xrEngine/CameraBase.h"              // only ~40, pretty heavy to compile
#include "xrEngine/Effector.h"                // ~80, very heavy to compile
#include "CameraEffector.h"                   // ~75, very heavy to compile
#include "alife_simulator.h"                  // ~80
#include "alife_update_manager.h"
#include "animation_utils.h"
#include "Artefact.h" // ~50
#include "character_hit_animations.h"
#include "character_shell_control.h" // ~65
#include "CharacterPhysicsSupport.h" // ~65
#include "danger_object.h"
#include "Inventory.h" // ~120
#include "MainMenu.h"
#include "map_location.h"
#include "map_location_defs.h"
#include "member_order.h"
#include "memory_manager.h"
#include "Missile.h"
#include "movement_manager_space.h"
#include "object_manager.h"
#include "PHDebug.h"
#include "PHDestroyable.h"
#include "PHDestroyableNotificate.h"
#include "PHSkeleton.h"
#include "property_evaluator.h"
#include "property_evaluator_const.h"
#include "quadtree.h"
#include "Random.hpp"                          // ~150
#include "xrScriptEngine/script_callback_ex.h" // ~120, VERY heavy to compile
#include "seniority_hierarchy_holder.h"
#include "setup_manager.h"
#include "sight_action.h"
#include "sight_manager.h"
#include "smart_cover.h"
#include "smart_cover_animation_planner.h"
#include "sound_player.h"
#include "space_restrictor.h"
#include "squad_hierarchy_holder.h"
#include "stalker_animation_manager.h"
#include "stalker_animation_pair.h"
#include "stalker_animation_script.h"
#include "stalker_planner.h"
#include "static_obstacles_avoider.h"             // ~60, VERY heavy to compile
#include "stalker_movement_manager_obstacles.h"   // ~60, INCREDIBLY heavy to compile
#include "stalker_movement_manager_smart_cover.h" // ~60, INCREDIBLY heavy to compile
#include "stalker_base_action.h"                  // ~30, INCREDIBLY heavy to compile
#include "stalker_decision_space.h"               // ~60, only enum's
#include "Spectator.h"                            // ~60, INCREDIBLY heavy to compile
#include "game_cl_base.h"
#include "steering_behaviour.h" // ~30, measurable compile time
#include "xrEngine/xr_level_controller.h"
#include "UIGameCustom.h" // ~85, quite heavy to compile
#include "UIGameSP.h"
#include "wallmark_manager.h"   // ~60, measurable compile time
#include "WeaponCustomPistol.h" // ~30, INCREDIBLY heavy to compile
#include "wrapper_abstract.h"
#include "ai/monsters/ai_monster_utils.h" // ~130, quite heavy to compile
#include "ai/monsters/control_animation.h"
#include "ai/monsters/control_animation_base.h"
#include "ai/monsters/control_com_defs.h"
#include "ai/monsters/control_combase.h"        // ~130
#include "ai/monsters/control_direction.h"      // ~130
#include "ai/monsters/control_jump.h"           // ~130
#include "ai/monsters/control_manager.h"        // ~130
#include "ai/monsters/control_manager_custom.h" // ~130
#include "ai/monsters/control_melee_jump.h"     // ~130
#include "ai/monsters/control_movement.h"       // ~130
#include "ai/monsters/control_path_builder.h"   // ~130
#include "ai/monsters/monster_corpse_manager.h" // ~130
#include "ai/stalker/ai_stalker.h"
#include "Include/xrRender/WallMarkArray.h" // ~80
// #include "xrAICore/Navigation/ai_object_location.h" // ~95, very heavy to compile
#include "xrAICore/Navigation/graph_engine.h"           // ~80, VERY heavy to compile
#include "xrAICore/Navigation/PatrolPath/patrol_path.h" // ~80, VERY heavy to compile
#ifdef DEBUG
#include "Include/xrRender/DebugRender.h"
#endif
