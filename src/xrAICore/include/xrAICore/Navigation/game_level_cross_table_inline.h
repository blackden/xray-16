////////////////////////////////////////////////////////////////////////////
//	Module 		: game_level_cross_table_inline.h
//	Created 	: 20.02.2003
//  Modified 	: 13.11.2003
//	Author		: Dmitriy Iassenev
//	Description : Cross table between game and level graphs inline functions
////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstring>

IC void CGameLevelCrossTable::CHeader::load(const void* data)
{
    const auto* bytes = static_cast<const u8*>(data);
    std::memcpy(&dwVersion, bytes + 0, sizeof(dwVersion));
    std::memcpy(&dwNodeCount, bytes + 4, sizeof(dwNodeCount));
    std::memcpy(&dwGraphPointCount, bytes + 8, sizeof(dwGraphPointCount));
    std::memcpy(&m_level_guid, bytes + 12, sizeof(m_level_guid));
    std::memcpy(&m_game_guid, bytes + 28, sizeof(m_game_guid));
}

IC CGameLevelCrossTable::CGameLevelCrossTable(LPCSTR fName)
{
    m_tpCrossTableVFS = FS.r_open(fName);
    R_ASSERT2(m_tpCrossTableVFS, "Can't open cross table!");

    IReader* chunk = m_tpCrossTableVFS->open_chunk(CROSS_TABLE_CHUNK_VERSION);
    R_ASSERT2(chunk, "Cross table is corrupted!");
    R_ASSERT2(chunk->length() >= CHeader::kDiskSize, "Cross table is corrupted!");
    u8 hdr_raw[CHeader::kDiskSize];
    chunk->r(hdr_raw, CHeader::kDiskSize);
    m_tCrossTableHeader.load(hdr_raw);
    chunk->close();

    ASSERT_XRAI_VERSION_MATCH(m_tCrossTableHeader.version(), "Cross table");

    m_chunk = m_tpCrossTableVFS->open_chunk(CROSS_TABLE_CHUNK_DATA);
    R_ASSERT2(m_chunk, "Cross table is corrupted!");
    m_tpaCrossTable = (CCell*)m_chunk->pointer();
}

IC CGameLevelCrossTable::CGameLevelCrossTable(const void* buffer, const u32& buffer_size)
{
    R_ASSERT2(buffer_size >= CHeader::kDiskSize, "Cross table buffer is truncated!");
    m_tCrossTableHeader.load(buffer);
    buffer = static_cast<const u8*>(buffer) + CHeader::kDiskSize;

    ASSERT_XRAI_VERSION_MATCH(m_tCrossTableHeader.version(), "Cross table");
    R_ASSERT2(buffer_size - CHeader::kDiskSize >=
                  static_cast<size_t>(m_tCrossTableHeader.level_vertex_count()) * sizeof(CCell),
              "Cross table buffer is truncated!");

    m_tpaCrossTable = (CCell*)buffer;
    m_chunk = nullptr;
    m_tpCrossTableVFS = nullptr;
}

IC CGameLevelCrossTable::~CGameLevelCrossTable()
{
    if (m_chunk)
        m_chunk->close();
    if (m_tpCrossTableVFS)
        FS.r_close(m_tpCrossTableVFS);
}

IC const CGameLevelCrossTable::CCell& CGameLevelCrossTable::vertex(u32 level_vertex_id) const
{
    VERIFY(level_vertex_id < header().level_vertex_count());
    return (m_tpaCrossTable[level_vertex_id]);
}

IC u32 CGameLevelCrossTable::CHeader::version() const
{
    return (dwVersion);
}
IC u32 CGameLevelCrossTable::CHeader::level_vertex_count() const
{
    return (dwNodeCount);
}
IC u32 CGameLevelCrossTable::CHeader::game_vertex_count() const
{
    return (dwGraphPointCount);
}
IC const xrGUID& CGameLevelCrossTable::CHeader::level_guid() const
{
    return (m_level_guid);
}
IC const xrGUID& CGameLevelCrossTable::CHeader::game_guid() const
{
    return (m_game_guid);
}
IC GameGraph::_GRAPH_ID CGameLevelCrossTable::CCell::game_vertex_id() const
{
    GameGraph::_GRAPH_ID out;
    std::memcpy(&out, &tGraphIndex, sizeof(out));
    return out;
}
IC float CGameLevelCrossTable::CCell::distance() const
{
    float out;
    std::memcpy(&out, &fDistance, sizeof(out));
    return out;
}
IC const CGameLevelCrossTable::CHeader& CGameLevelCrossTable::header() const
{
    return (m_tCrossTableHeader);
}
