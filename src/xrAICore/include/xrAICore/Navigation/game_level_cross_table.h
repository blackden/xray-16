////////////////////////////////////////////////////////////////////////////
//	Module 		: game_level_cross_table.h
//	Created 	: 20.02.2003
//  Modified 	: 13.11.2003
//	Author		: Dmitriy Iassenev
//	Description : Cross table between game and level graphs
////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstring>

#include "Common/LevelStructure.hpp"
#include "xrAICore/Navigation/game_graph_space.h"

#define CROSS_TABLE_NAME "level.gct"

#define CROSS_TABLE_CHUNK_VERSION 0
#define CROSS_TABLE_CHUNK_DATA 1

class CGameLevelCrossTable
{
#ifdef AI_COMPILER
    friend class CLevelGameGraph;
    friend class CCrossTableBuilder;
    friend class CRenumbererConverter;
    friend class CGameGraphBuilder;
#endif // AI_COMPILER

public:
    class CHeader
    {
        u32 dwVersion;
        u32 dwNodeCount;
        u32 dwGraphPointCount;
        xrGUID m_level_guid;
        xrGUID m_game_guid;

    public:
        static constexpr size_t kDiskSize = 44;

        IC void load(const void* data);
        IC u32 version() const;
        IC u32 level_vertex_count() const;
        IC u32 game_vertex_count() const;
        IC const xrGUID& level_guid() const;
        IC const xrGUID& game_guid() const;

#ifdef AI_COMPILER
        friend class CLevelGameGraph;
        friend class CCrossTableBuilder;
        friend class CRenumbererConverter;
        friend class CGameGraphBuilder;
#endif // AI_COMPILER
    };
    static_assert(alignof(CHeader) >= alignof(xrGUID), "CHeader must preserve natural xrGUID alignment");

#pragma pack(push, 1)
    class CCell
    {
        GameGraph::_GRAPH_ID tGraphIndex;
        float fDistance;

    public:
        IC GameGraph::_GRAPH_ID game_vertex_id() const;
        IC float distance() const;
#ifdef AI_COMPILER
        friend class CLevelGameGraph;
        friend class CCrossTableBuilder;
        friend class CRenumbererConverter;
        friend class CGameGraphBuilder;
#endif // AI_COMPILER
    };
#pragma pack(pop)
    static_assert(sizeof(CCell) == 6 && alignof(CCell) == 1, "CCell must be 6B packed");

private:
    CHeader m_tCrossTableHeader;
    CCell* m_tpaCrossTable;

private:
    IReader* m_tpCrossTableVFS;
    IReader* m_chunk;

public:
    IC CGameLevelCrossTable(const void* buffer, const u32& buffer_size);
    IC CGameLevelCrossTable(LPCSTR fName);

public:
    IC virtual ~CGameLevelCrossTable();
    IC const CCell& vertex(u32 level_vertex_id) const;
    IC const CHeader& header() const;
};

#include "xrAICore/Navigation/game_level_cross_table_inline.h"
