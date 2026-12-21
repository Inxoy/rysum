#pragma once

#include <array>
#include <juce_core/juce_core.h>

namespace rysum
{
/** Room models that come with the plugin (the 3D view: "Raummodell laden"). They are made here as
 *  OBJ text - z up, metres, the inner corner of the room at 0 / 0 / 0 - and written into
 *  Documents/Rysum/Modelle, so they are ordinary files: loaded like any model, remembered by the
 *  project by their path, and open to be looked at or changed in a 3D program.
 *
 *  What makes a model work well here, and what these keep to: closed all round (floor, walls,
 *  roof), walls with a thickness, a free place where the listener stands, nothing lower than a
 *  step (45 cm) that is meant to stop you, steps of 20 cm where you are meant to climb, and a few
 *  hundred to two thousand triangles. */
struct BuiltInRoom
{
    const char *file;  // the file's name in the folder
    const char *name;  // as shown in the menu
    const char *about; // one line: what it is
    float listenX, listenY; // a good place to listen from (0 .. 1 across / along the model)
    juce::String (*make)();
    /** what the room's surfaces are made of, set on the Saal when the room is chosen from the menu
        (absorption walls, floor + ceiling, high damping, scattering); < 0 = leave the Saal's own */
    float absWalls = -1.0f, absFloor = -1.0f, highDamp = -1.0f, scatter = -1.0f;
};

/** the red room (chosen from the menu it switches "Fotoreal" on: in the print it is grey) */
inline constexpr const char *kRedRoomFile = "rysum_roter_raum.obj";

/** all of them, in the order of the menu */
const std::vector<BuiltInRoom> &builtInRooms();

/** the colours the models use (the MTL file beside them) */
juce::String builtInRoomMaterials();
inline const char *builtInRoomMaterialFile()
{
    return "rysum_modelle.mtl";
}

/** Writes room 'index' (and the materials) into 'folder' if it is not there or differs from what
 *  this version makes. Returns the file (which may not exist if the folder cannot be written). */
juce::File writeBuiltInRoom(int index, const juce::File &folder);

/** the built-in room with this file name (-1 = none) */
int builtInRoomIndex(const juce::String &fileName);

/** The Philips Pavilion's loudspeaker routes, after the descriptions (rows of loudspeakers on the
    shells along which the sounds of the Poeme electronique travelled; the real routes are not known
    in detail), as seen from the room's listening place: 0 = round the walls, 12 degrees up; 1 = from
    low on the wall half way round up to the highest spike; 2 = from the second spike over to the
    third and down from it. 'count' points evenly along the route, each 'inset' metres in front of
    the shell (on the line from the listening place), in the coordinates of the loaded model. */
constexpr int kPavilionRoutes = 3;
std::vector<std::array<float, 3>> pavilionRoute(int route, int count, float inset = 0.4f);

/** room 'index' as triangles (9 floats each), moved so that its lowest corner is at 0 / 0 / 0 as a
    loaded model is; 'size' = its bounding box (m). For checks without the 3D view. */
std::vector<float> builtInRoomTriangles(int index, float size[3]);
} // namespace rysum
