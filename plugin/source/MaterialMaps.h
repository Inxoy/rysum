#pragma once

#include <juce_opengl/juce_opengl.h>

namespace rysum
{
/** The surfaces of the 3D Saal as textures, made once by the graphics card: colour and height, relief, polish and
    hollows of every material. Both the photographic picture (PhotoGpu) and the print (GpuPicture) read them, so a
    joint is as deep in the one as in the other. All calls on the thread of the current context (OpenGL 3.2). */
class MaterialMaps
{
public:
    enum Layer { ashlar = 0, plaster, panelling, curtain, slabs, boards, carpet, grain, tin, numLayers };
    /** makes them (again: nothing); false if the card cannot - surfaces are then drawn flat */
    bool create (juce::String& why);
    void release();
    bool isMade() const noexcept { return colour != 0; }
    unsigned colourTex() const noexcept { return colour; }       // rgb: the square root of the colour; a: height (1 = the surface, 0 = as deep as it goes)
    unsigned reliefTex() const noexcept { return relief; }       // normal x, y; roughness; hollow (0) or open (1)
    /** shader text: how large a tile is and how deep its relief goes (m) - "vec3 matTile (int layer)" */
    static const char* tileFunction();

private:
    unsigned colour = 0, relief = 0;
};
} // namespace rysum
