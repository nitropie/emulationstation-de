//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  RendererOpenGLTests.cpp
//
//  Regression tests for headless OpenGL texture handle initialisation.
//

#include "TestHarness.h"

#include "GuiComponent.h"
#include "ThemeData.h"
#include "renderers/Renderer.h"
#include "renderers/RendererOpenGL.h"
#include "resources/ResourceManager.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb-ft.h>

#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

// Font::FontTexture is private to Font and its teardown is what the regression test
// exercises, so expose it to this test translation unit only.
#define private public
#include "resources/Font.h"
#undef private

namespace
{
    unsigned int sGlDeleteTexturesCalls {0};

    // Fill the stack area below the current frame with a non-zero pattern so an
    // uninitialised local texture handle is deterministically non-zero.
    __attribute__((noinline)) void poisonStack()
    {
        volatile unsigned char pattern[4096];
        for (unsigned int i {0}; i < sizeof(pattern); ++i)
            pattern[i] = 0xA5;
    }
} // namespace

// Replace the linked OpenGL entry point so the test can count deletion attempts without
// an active context.
extern "C" void APIENTRY glDeleteTextures(GLsizei n, const GLuint* textures)
{
    (void)n;
    (void)textures;
    ++sGlDeleteTexturesCalls;
}

TEST_CASE(RendererOpenGLCreateTextureReturnsZeroWithoutContext)
{
    unsigned char pixel[4] {0, 0, 0, 0};

    poisonStack();
    const unsigned int texture {RendererOpenGL::getInstance()->createTexture(
        0, Renderer::TextureType::RED, true, true, false, false, 1, 1, pixel)};

    EXPECT(texture == 0);
}

TEST_CASE(RendererOpenGLFontTextureTeardownSkipsZeroHandle)
{
    sGlDeleteTexturesCalls = 0;
    {
        Font::FontTexture fontTexture {32};
        EXPECT(fontTexture.textureId == 0);

        poisonStack();
        fontTexture.initTexture();

        EXPECT(fontTexture.textureId == 0);
    }

    EXPECT(sGlDeleteTexturesCalls == 0);
}
