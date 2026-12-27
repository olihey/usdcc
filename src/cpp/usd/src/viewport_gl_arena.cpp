#include "viewport_gl_arena.h"

#include <pxr/imaging/hgi/tokens.h>
#include <pxr/imaging/hgiGL/hgi.h>

namespace usdcc::usd {

struct GlArena::Impl {
    PXR_NS::HgiGL* gl = nullptr;
    PXR_NS::HgiGLContextArenaHandle arena;
};

GlArena::GlArena(PXR_NS::Hgi* hgi) {
    if (!hgi || hgi->GetAPIName() != PXR_NS::HgiTokens->OpenGL) return;
    auto* gl = static_cast<PXR_NS::HgiGL*>(hgi);
    m_impl = new Impl{gl, gl->CreateContextArena()};
}

GlArena::~GlArena() {
    if (!m_impl) return;
    // Its framebuffers are deleted in the context current now: the viewport's.
    m_impl->gl->SetContextArena(PXR_NS::HgiGLContextArenaHandle());
    m_impl->gl->DestroyContextArena(&m_impl->arena);
    delete m_impl;
}

GlArena::Use::Use(const GlArena* arena) : m_arena(arena && arena->m_impl ? arena : nullptr) {
    if (m_arena) m_arena->m_impl->gl->SetContextArena(m_arena->m_impl->arena);
}

GlArena::Use::~Use() {
    if (m_arena) m_arena->m_impl->gl->SetContextArena(PXR_NS::HgiGLContextArenaHandle());
}

}  // namespace usdcc::usd
