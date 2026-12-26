#pragma once

namespace xray::render::RENDER_NAMESPACE
{
//	Interface
#if defined(USE_OGL)
IC HRESULT CreateQuery(GLuint* pQuery, D3D_QUERY type);
IC HRESULT GetData(GLuint query, void* pData, u32 DataSize);
IC HRESULT BeginQuery(GLuint query);
IC HRESULT EndQuery(GLuint query);
IC HRESULT ReleaseQuery(GLuint pQuery);
#elif defined(USE_SDL_GPU)
IC HRESULT CreateQuery(u32* pQuery, D3D_QUERY type);
IC HRESULT GetData(u32 query, void* pData, u32 DataSize);
IC HRESULT BeginQuery(u32 query);
IC HRESULT EndQuery(u32 query);
IC HRESULT ReleaseQuery(u32 pQuery);
#else
#error No graphics API selected or enabled!
#endif

//	Implementation

#if defined(USE_OGL)

IC HRESULT CreateQuery(GLuint* pQuery, D3D_QUERY type)
{
    R_ASSERT(type == D3D_QUERY_OCCLUSION);
    glGenQueries(1, pQuery);
    return S_OK;
}

constexpr GLenum OCCLUSION_QUERY_TARGET = GL_SAMPLES_PASSED;

IC HRESULT GetData(GLuint query, void* pData, u32 DataSize)
{
    if (DataSize == sizeof(GLint64))
        CHK_GL(glGetQueryObjecti64v(query, GL_QUERY_RESULT, (GLint64*)pData));
    else
        CHK_GL(glGetQueryObjectiv(query, GL_QUERY_RESULT, (GLint*)pData));
    return S_OK;
}

IC HRESULT BeginQuery(GLuint query)
{
    CHK_GL(glBeginQuery(OCCLUSION_QUERY_TARGET, query));
    return S_OK;
}

IC HRESULT EndQuery(GLuint query)
{
    CHK_GL(glEndQuery(OCCLUSION_QUERY_TARGET));
    return S_OK;
}

IC HRESULT ReleaseQuery(GLuint query)
{
    CHK_GL(glDeleteQueries(1, &query));
    return S_OK;
}

#elif defined(USE_SDL_GPU)

// Conservative non-culled occlusion fallback: SDL_GPU exposes no hardware occlusion query API.
IC HRESULT CreateQuery(u32* pQuery, D3D_QUERY type)
{
    R_ASSERT(type == D3D_QUERY_OCCLUSION);
    *pQuery = 1;
    return S_OK;
}

IC HRESULT GetData(u32 /*query*/, void* pData, u32 DataSize)
{
    if (pData && DataSize)
        memset(pData, 0xff, DataSize);
    return S_OK;
}

IC HRESULT BeginQuery(u32 /*query*/)
{
    return S_OK;
}

IC HRESULT EndQuery(u32 /*query*/)
{
    return S_OK;
}

IC HRESULT ReleaseQuery(u32 /*query*/)
{
    return S_OK;
}

#else
#error No graphics API selected or enabled!
#endif
} // namespace xray::render::RENDER_NAMESPACE
