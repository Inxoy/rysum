#pragma once
#include "Walk3D.h"

namespace rysum
{
/** The light in the air of the 3D view (LightFrame, Walk3D.h) drawn by the graphics card over a finished picture:
    rays as soft volumes that end where something stands in them, and the trails as ribbons. Raster::addLight does
    the same on the processor. All calls on the thread of the current context. */
class LightGpu
{
public:
    ~LightGpu();
    bool create();
    void release();
    void draw (const LightFrame&);

private:
    unsigned int beamId = 0, stripId = 0, vao = 0, vbo = 0, depthTex = 0;
    int depthW = 0, depthH = 0;
    int uBeams = -1, uBeamN = -1, uTan = -1, uClock = -1, uPass = -1, uDepthB = -1, uDepthS = -1;
};
} // namespace rysum
