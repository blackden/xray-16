add_library(xrAICore)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI"
    FILES
    AISpaceBase.cpp
    include/xrAICore/AISpaceBase.hpp
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Component\\ProblemSolver"
    FILES
    include/xrAICore/Components/problem_solver.h
    include/xrAICore/Components/problem_solver_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Component\\ProblemSolver\\ConditionState"
    FILES
    include/xrAICore/Components/condition_state.h
    include/xrAICore/Components/condition_state_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Component\\ProblemSolver\\ConditionState\\ScriptWorldState"
    FILES
    Components/script_world_state_script.cpp
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Component\\ProblemSolver\\OperatorAbstract"
    FILES
    include/xrAICore/Components/operator_abstract.h
    include/xrAICore/Components/operator_abstract_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Component\\ProblemSolver\\OperatorCondition"
    FILES
    include/xrAICore/Components/operator_condition.h
    include/xrAICore/Components/operator_condition_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Component\\ProblemSolver\\OperatorCondition\\ScriptWorldProperty"
    FILES
    Components/script_world_property_script.cpp
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\GameGraph"
    FILES
    include/xrAICore/Navigation/game_graph.h
    include/xrAICore/Navigation/game_graph_inline.h
    Navigation/game_graph_script.cpp
    include/xrAICore/Navigation/game_graph_space.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\GameLevelCrossTable"
    FILES
    include/xrAICore/Navigation/game_level_cross_table.h
    include/xrAICore/Navigation/game_level_cross_table_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\GraphAbstract"
    FILES
    include/xrAICore/Navigation/graph_abstract.h
    include/xrAICore/Navigation/graph_abstract_inline.h
    include/xrAICore/Navigation/graph_edge.h
    include/xrAICore/Navigation/graph_edge_inline.h
    include/xrAICore/Navigation/graph_vertex.h
    include/xrAICore/Navigation/graph_vertex_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\LevelGraph"
    FILES
    Navigation/level_graph.cpp
    include/xrAICore/Navigation/level_graph.h
    include/xrAICore/Navigation/level_graph_inline.h
    include/xrAICore/Navigation/level_graph_manager.h
    include/xrAICore/Navigation/level_graph_space.h
    Navigation/level_graph_vertex.cpp
    include/xrAICore/Navigation/level_graph_vertex_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\ObjectLocation"
    FILES
    include/xrAICore/Navigation/ai_object_location.h
    include/xrAICore/Navigation/ai_object_location_impl.h
    include/xrAICore/Navigation/ai_object_location_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\Algorithms\\AStar"
    FILES
    include/xrAICore/Navigation/a_star.h
    include/xrAICore/Navigation/a_star_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\Algorithms\\Dijkstra"
    FILES
    include/xrAICore/Navigation/dijkstra.h
    include/xrAICore/Navigation/dijkstra_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\DataStorages\\Constructors"
    FILES
    include/xrAICore/Navigation/data_storage_constructor.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\DataStorages\\PathBuilders"
    FILES
    include/xrAICore/Navigation/edge_path.h
    include/xrAICore/Navigation/edge_path_inline.h
    include/xrAICore/Navigation/vertex_path.h
    include/xrAICore/Navigation/vertex_path_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\DataStorages\\PriorityQueues"
    FILES
    include/xrAICore/Navigation/data_storage_binary_heap.h
    include/xrAICore/Navigation/data_storage_binary_heap_inline.h
    include/xrAICore/Navigation/data_storage_bucket_list.h
    include/xrAICore/Navigation/data_storage_bucket_list_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\DataStorages\\VertexAllocators"
    FILES
    include/xrAICore/Navigation/vertex_allocator_fixed.h
    include/xrAICore/Navigation/vertex_allocator_fixed_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\DataStorages\\VertexManagers"
    FILES
    include/xrAICore/Navigation/vertex_manager_fixed.h
    include/xrAICore/Navigation/vertex_manager_fixed_inline.h
    include/xrAICore/Navigation/vertex_manager_hash_fixed.h
    include/xrAICore/Navigation/vertex_manager_hash_fixed_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\GraphEngine"
    FILES
    include/xrAICore/Navigation/graph_engine.h
    include/xrAICore/Navigation/graph_engine_inline.h
    include/xrAICore/Navigation/graph_engine_space.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\PathManagers"
    FILES
    include/xrAICore/Navigation/PathManagers/path_manager.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\PathManagers\\Game"
    FILES
    include/xrAICore/Navigation/PathManagers/path_manager_game.h
    include/xrAICore/Navigation/PathManagers/path_manager_game_inline.h
    include/xrAICore/Navigation/PathManagers/path_manager_game_level.h
    include/xrAICore/Navigation/PathManagers/path_manager_game_level_inline.h
    include/xrAICore/Navigation/PathManagers/path_manager_game_vertex.h
    include/xrAICore/Navigation/PathManagers/path_manager_game_vertex_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\PathManagers\\Generic"
    FILES
    include/xrAICore/Navigation/PathManagers/path_manager_generic.h
    include/xrAICore/Navigation/PathManagers/path_manager_generic_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\PathManagers\\Level"
    FILES
    include/xrAICore/Navigation/PathManagers/path_manager_level.h
    include/xrAICore/Navigation/PathManagers/path_manager_level_inline.h
    include/xrAICore/Navigation/PathManagers/path_manager_level_flooder.h
    include/xrAICore/Navigation/PathManagers/path_manager_level_flooder_inline.h
    include/xrAICore/Navigation/PathManagers/path_manager_level_nearest_vertex.h
    include/xrAICore/Navigation/PathManagers/path_manager_level_nearest_vertex_inline.h
    include/xrAICore/Navigation/PathManagers/path_manager_level_straight_line.h
    include/xrAICore/Navigation/PathManagers/path_manager_level_straight_line_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\PathManagers\\Params"
    FILES
    include/xrAICore/Navigation/PathManagers/path_manager_params.h
    include/xrAICore/Navigation/PathManagers/path_manager_params_flooder.h
    include/xrAICore/Navigation/PathManagers/path_manager_params_game_level.h
    include/xrAICore/Navigation/PathManagers/path_manager_params_game_vertex.h
    include/xrAICore/Navigation/PathManagers/path_manager_params_nearest_vertex.h
    include/xrAICore/Navigation/PathManagers/path_manager_params_straight_line.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\Pathfinding\\PathManagers\\Solver"
    FILES
    include/xrAICore/Navigation/PathManagers/path_manager_solver.h
    include/xrAICore/Navigation/PathManagers/path_manager_solver_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\PatrolPath"
    FILES
    Navigation/PatrolPath/patrol_path.cpp
    include/xrAICore/Navigation/PatrolPath/patrol_path.h
    include/xrAICore/Navigation/PatrolPath/patrol_path_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\PatrolPath\\Params"
    FILES
    Navigation/PatrolPath/patrol_path_params.cpp
    include/xrAICore/Navigation/PatrolPath/patrol_path_params.h
    include/xrAICore/Navigation/PatrolPath/patrol_path_params_inline.h
    Navigation/PatrolPath/patrol_path_params_script.cpp
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\PatrolPath\\PatrolPoint"
    FILES
    Navigation/PatrolPath/patrol_point.cpp
    include/xrAICore/Navigation/PatrolPath/patrol_point.h
    include/xrAICore/Navigation/PatrolPath/patrol_point_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "AI\\Navigation\\PatrolPath\\Storage"
    FILES
    Navigation/PatrolPath/patrol_path_storage.cpp
    include/xrAICore/Navigation/PatrolPath/patrol_path_storage.h
    include/xrAICore/Navigation/PatrolPath/patrol_path_storage_inline.h
)

target_sources_grouped(
    TARGET xrAICore
    NAME "Kernel"
    FILES
    pch.cpp
    pch.hpp
)


target_include_directories(xrAICore
    PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"

    PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/xrAICore"
    "${XRAY_SOURCE_DIR}/sdk/include"
)

target_link_libraries(xrAICore
    PRIVATE
    xrCore
    xrVfs
    xrEngine
    xrMiscMath
    xrScriptEngine
)

set_target_properties(xrAICore PROPERTIES
    PREFIX ""
)

target_precompile_headers(xrAICore
    PRIVATE
    pch.hpp
)
