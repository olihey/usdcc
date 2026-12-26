#pragma once

// HgiGL keeps the framebuffer objects it makes in an arena, and GL contexts don't share
// framebuffer objects. Viewports that draw through one Hgi, each in its own context
// (viewport_hydra.cpp, phase 5), each need an arena of their own, current while they draw: or
// one viewport's framebuffer is used, or freed, in another's context, where its name is some
// other object or none. What draws in one viewport's context (its renderer and the layers over
// it, viewport_layers.h) shares one. Nothing for an Hgi other than HgiGL (Metal, Vulkan).
//
// Apart from viewport_hydra.cpp: HgiGL's headers and Qt's OpenGL ones don't go together.

#include <pxr/pxr.h>

PXR_NAMESPACE_OPEN_SCOPE
class Hgi;
PXR_NAMESPACE_CLOSE_SCOPE

namespace usdcc::usd {

class GlArena {
public:
    // Needs the viewport's context current, now and when it goes.
    explicit GlArena(PXR_NS::Hgi* hgi);
    ~GlArena();
    GlArena(const GlArena&) = delete;
    GlArena& operator=(const GlArena&) = delete;

    // While one lives, the arena is the Hgi's current one; after, its default arena is.
    class Use {
    public:
        explicit Use(const GlArena* arena);
        ~Use();
        Use(const Use&) = delete;
        Use& operator=(const Use&) = delete;

    private:
        const GlArena* m_arena;
    };

private:
    struct Impl;
    Impl* m_impl = nullptr;  // null for an Hgi other than HgiGL
};

}  // namespace usdcc::usd
