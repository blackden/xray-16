#include "stdafx.h"
#include "core/Crypto/trivial_encryptor.h"
#include "math/Random32.hpp"

trivial_encryptor g_trivial_encryptor;

class random32
{
    CRandom32 generator;

public:
    random32() = delete;

    explicit random32(u32 seed) { generator.seed(seed); }

    u32 random(u32 range) { return generator.random(range); }
};

trivial_encryptor::trivial_encryptor()
    : m_key_russian({2048, 20091958, 20031955}), m_key_worldwide({1024, 6011979, 24031979})
{
    build_tables(m_key_russian, m_tables_russian);
    build_tables(m_key_worldwide, m_tables_worldwide);
}

void trivial_encryptor::build_tables(const key& k, table_set& out)
{
    out.m_key = k;

    for (u32 i = 0; i < alphabet_size; ++i)
        out.m_alphabet[i] = (type)i;

    random32 temp(out.m_key.m_table_seed);

    for (u32 i = 0; i < out.m_key.m_table_iterations; ++i)
    {
        u32 j = temp.random(alphabet_size);
        u32 k_idx = temp.random(alphabet_size);
        while (j == k_idx)
            k_idx = temp.random(alphabet_size);

        std::swap(out.m_alphabet[j], out.m_alphabet[k_idx]);
    }

    for (u32 i = 0; i < alphabet_size; ++i)
        out.m_alphabet_back[out.m_alphabet[i]] = (type)i;
}

const trivial_encryptor::table_set& trivial_encryptor::select_tables(key_flag what) const
{
    if (what == key_flag::russian)
        return m_tables_russian;
    if (what == key_flag::worldwide)
        return m_tables_worldwide;
    R_ASSERT(!"Unknown encryption key!");
    return m_tables_worldwide;
}

void trivial_encryptor::encode(pcvoid source, const u32& source_size, pvoid destination,
                               key_flag what /*= key_flag::worldwide*/) const
{
    const table_set& tables = select_tables(what);
    random32 temp(tables.m_key.m_encrypt_seed);

    const u8* I = (const u8*)source;
    const u8* E = (const u8*)source + source_size;
    u8* J = (u8*)destination;
    for (; I != E; ++I, ++J)
        *J = tables.m_alphabet[*I] ^ type(temp.random(alphabet_size) & 0xff);
}

void trivial_encryptor::decode(pcvoid source, const u32& source_size, pvoid destination,
                               key_flag what /*= key_flag::worldwide*/) const
{
    const table_set& tables = select_tables(what);
    random32 temp(tables.m_key.m_encrypt_seed);

    const u8* I = (const u8*)source;
    const u8* E = (const u8*)source + source_size;
    u8* J = (u8*)destination;
    for (; I != E; ++I, ++J)
        *J = tables.m_alphabet_back[(*I) ^ type(temp.random(alphabet_size) & 0xff)];
}
