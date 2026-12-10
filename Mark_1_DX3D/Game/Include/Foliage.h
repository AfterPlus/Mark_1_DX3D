#pragma once

#include <windows.h>
#include <functional>
#include <map>
#include <vector>
#include "RendererClass.h"
#include "Foliage/FoliageSystem.h"
#include "TextureClass.h"
#include "Road.h"

// Grass on both sides of the endless road. Every grass model in Resources/Grass (converted by
// Tools/blender/dh_export_grass.py) is scattered beside the road with its own size, rotation, tint and wind phase.
// Placement is a pure function of the road distance, so the same tufts are always in the same places.
//
// The grass is kept in chunks (CHUNK_LENGTH metres of road on one side, split into bands of distance from the road).
// A chunk is built once when it comes into range and dropped when it leaves, so driving only ever builds the few new
// chunks. Each chunk owns a fixed-size slot of the instance buffer, so a new chunk is written into a free slot and only
// that slot is uploaded to the GPU (FoliageMultiMesh dirty regions). The engine's FoliageSystem culls, fades and thins
// each band.
class Foliage
{
public:
    Foliage();

    // Loads the models and the shared grass texture. Returns false (and draws nothing) when they are missing;
    // the game runs fine without grass.
    bool Initialize(RendererClass* renderer);
    void Shutdown();

    // Ground height at (road distance, metres right of the centre line), where the roots are put.
    typedef std::function<float(float s, float lateral)> GroundHeight;

    // Makes sure the grass exists between road distances startS and endS (builds new chunks, drops old ones).
    void Rebuild(const Road& road, float startS, float endS, const GroundHeight& groundHeight);

    // Advances the wind, and pushes the grass aside around the car (carPosition = its base, heading in radians) and
    // along the trail it leaves.
    void Update(float dt, const XMFLOAT3& carPosition, float carHeading);

    // nullptr when there is nothing to draw. Not const: the renderer uploads and clears the multimesh's dirty regions.
    FoliageSystem* GetSystem();

private:
    enum { TYPE_COUNT = 6, BAND_COUNT = 3 };

    struct GrassType
    {
        const char* name;       // Resources/Models/<name>.txt
        float density;          // tufts per metre of road, per side
        float minHeight, maxHeight;     // metres
        float minWidth, maxWidth;       // sideways scale
        float lodDistance;      // metres from the camera where it starts thinning out (heavy models thin out sooner) ...
        float lodMinKeep;       // ... down to this share far away
        ModelClass* model;
    };

    // One stretch of road on one side. Its grass is split into bands by distance from the road, each band with its own
    // bounding sphere, so the near band and the far band are culled and thinned separately.
    struct Chunk
    {
        int slot;                                   // its part of the multimesh: [slot * m_slotSize, ...)
        int first[BAND_COUNT][TYPE_COUNT];          // where each band / model starts in the multimesh ...
        int count[BAND_COUNT][TYPE_COUNT];          // ... and how many (sorted by lodRank)
        FoliageBounds bounds[BAND_COUNT];           // roots and tips, grown for the widest tuft and the wind lean
    };

    void BuildChunk(const Road& road, const GroundHeight& groundHeight, int slice, int side, Chunk& chunk);
    void PlaceCell(const Road& road, const GroundHeight& groundHeight, int cell, int side);
    int AllocateSlot();
    void AddSystemChunks(int key, const Chunk& chunk);
    void RemoveSystemChunks(int key);
    static uint64_t SystemChunkKey(int key, int band, int type);

private:
    GrassType m_types[TYPE_COUNT];
    TextureClass m_texture;
    bool m_textureLoaded;
    bool m_ready;
    std::map<int, Chunk> m_chunks;      // key = slice * 2 + (side > 0)
    int m_slotSize;                     // most instances one chunk can have
    std::vector<int> m_freeSlots;
    std::vector<FoliageInstance> m_build[BAND_COUNT][TYPE_COUNT];   // scratch space while a chunk is built
    FoliageSystem m_system;
    float m_time;

    // Where the car has been: these points keep the grass flattened for a while after it has passed.
    enum { TRAIL_POINTS = 5 };
    XMFLOAT3 m_trail[TRAIL_POINTS];
    float m_trailStrength[TRAIL_POINTS];
    int m_trailNext;
};
