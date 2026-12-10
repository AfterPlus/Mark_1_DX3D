#pragma once
#ifndef FOLIAGESYSTEM_H
#define FOLIAGESYSTEM_H

#include <cstdint>
#include <vector>
#include <unordered_map>
#include <directxmath.h>
#include "ModelClass.h"
#include "FrustumClass.h"

using namespace DirectX;

// Mass foliage in the style of Godot's MultiMesh + scene culling (GODOT_PHYSICS_AND_FOLIAGE_REFERENCE, Part B):
//   B2/B6  one mesh drawn N times per instanced draw call, per-instance data in one GPU buffer;
//   B3     a compact per-instance format (28 bytes instead of Godot's 48-80);
//   B4     CPU mirror + 512-instance dirty regions, uploaded once per frame (everything at once when many are dirty);
//   B7     instances are chunked into small world patches, each with its own tight AABB, culled as a whole;
//   B8     per-type visibility ranges with a margin, hysteresis when not fading, dithered fade when fading;
//   B9     per-chunk mesh LOD by projected edge length;
//   B6     visible_instances-style density control: instances sorted by a random rank, far chunks draw a prefix;
//   B11    draws sorted by mesh, then near to far; foliage casts no shadows.

// One copy of a foliage model as the game writes it. Models are 1 unit tall with the root at the origin.
struct FoliageInstance
{
    XMFLOAT3 position;      // root, on the ground
    float yaw;              // radians around Y
    float height;           // metres
    float width;            // sideways scale relative to the height (1 = model's own proportions)
    float phase;            // wind phase, so neighbours do not sway in step (the "INSTANCE_CUSTOM" of B5)
    float stiffness;        // 0 = does not move, 1 = full wind
    XMFLOAT3 tint;          // rgb colour multiplier, 0..2
    float lodRank;          // 0..1, random. Far chunks draw only the instances whose rank is below the kept share,
                            // so a chunk's range must be sorted by it (the kept ones are then a prefix)
};

// The GPU layout of an instance: 28 bytes (B3 "optimization idea").
//   TEXCOORD1  R32G32B32A32_FLOAT  position.xyz, yaw
//   TEXCOORD2  R16G16B16A16_FLOAT  height, width, phase, lodRank
//   TEXCOORD3  R8G8B8A8_UNORM      tint.rgb / 2, stiffness
struct FoliageInstancePacked
{
    XMFLOAT3 position;
    float yaw;
    uint16_t shape[4];
    uint32_t tintStiffness;
};

FoliageInstancePacked PackFoliageInstance(const FoliageInstance& instance);

// Wind for the whole field (vertex-shader wind, B5): no CPU cost per instance.
struct FoliageWind
{
    XMFLOAT2 direction;     // XZ, normalised
    float strength;         // how far the tips lean, in blade heights
    float speed;            // sway speed
    float time;             // seconds, keeps running
    float lodMaxWiden;      // thinned-out instances get up to this much wider, so the far field still looks full
};

// Something that pushes the grass aside (the car, and the trail it leaves): the blades within `radius` of `position`
// bend away from it and flatten, by up to `strength` (0..1). Done in the vertex shader, no CPU cost per instance.
struct FoliageInteractor
{
    XMFLOAT3 position;
    float radius;
    float strength;
};

struct FoliageRange
{
    int first, count;
};

struct FoliageBounds
{
    XMFLOAT3 minimum;
    XMFLOAT3 maximum;
};

// The share of a type's instances drawn at `distance` metres: all of them up to lodDistance, then falling with the
// square of the distance (so the number on screen per pixel stays about the same). FoliageVS.HLSL uses the same formula.
inline float FoliageKeepShare(float distance, float lodDistance, float minKeep)
{
    float share;

    if(distance <= lodDistance)
    {
        return 1.0f;
    }

    share = (lodDistance / distance) * (lodDistance / distance);

    return share > minKeep ? share : minKeep;
}

// Godot's MultiMesh storage (B2-B4): a CPU copy of every instance (packed), with the instances that changed tracked in
// blocks of 512. The renderer uploads the dirty blocks once per frame.
class FoliageMultiMesh
{
public:
    static const int DIRTY_REGION_SIZE = 512;
    static const int MAX_SEPARATE_REGIONS = 32;

    FoliageMultiMesh();

    // Grows or shrinks the capacity, keeping the existing data. The GPU buffer is recreated (one full upload).
    void Resize(int instanceCount);
    int GetInstanceCount() const { return (int)m_data.size(); }

    // -1 = all. Only instances [0, visible) are uploaded and may be drawn.
    void SetVisibleInstances(int count) { m_visibleInstances = count; }
    int GetVisibleInstances() const { return m_visibleInstances < 0 ? (int)m_data.size() : m_visibleInstances; }

    void SetInstance(int index, const FoliageInstance& instance);
    void SetInstances(int first, const FoliageInstance* instances, int count);
    // multimesh_set_buffer: replaces everything (one full upload).
    void SetBuffer(const FoliageInstance* instances, int count);

    const FoliageInstancePacked* GetPackedData() const { return m_data.empty() ? nullptr : m_data.data(); }

    // Changes whenever the buffer must be recreated (size change); the renderer compares it with what it uploaded.
    unsigned int GetGeneration() const { return m_generation; }

    // B4 upload rule: with more than 32 dirty regions, or more than half of the visible ones, one transfer of the whole
    // visible range; otherwise one transfer per run of dirty regions.
    void CollectUploads(std::vector<FoliageRange>& out) const;
    void ClearDirty();
    bool IsDirty() const { return m_dirtyCount > 0; }

private:
    void MarkDirty(int first, int count);

    std::vector<FoliageInstancePacked> m_data;
    std::vector<unsigned char> m_dirtyRegions;
    int m_dirtyCount;
    int m_visibleInstances;
    unsigned int m_generation;
};

enum class FoliageFadeMode
{
    Disabled,       // hard cut at the range ends, with hysteresis so it does not flicker at the boundary
    Self            // dithered fade over [end - margin, end + margin] (stays in the opaque pass)
};

// One mesh LOD: the model and its simplification error in metres (0 for the full mesh).
struct FoliageLod
{
    ModelClass* model;
    float edgeLength;
};

// One kind of foliage (one mesh with its LODs, one material).
struct FoliageType
{
    static const int MAX_LODS = 4;

    FoliageLod lods[MAX_LODS];
    int lodCount;               // 0 = nothing loaded, never drawn
    float lodBias;              // > 1 keeps detailed LODs further away

    // Density: up to lodDistance every instance is drawn, then (lodDistance / d)^2 of them, at least lodMinKeep.
    float lodDistance;
    float lodMinKeep;

    // B8 visibility range (metres from the camera to the nearest point of a chunk). 0 = no limit.
    float visibilityBegin;
    float visibilityBeginMargin;
    float visibilityEnd;
    float visibilityEndMargin;
    FoliageFadeMode fadeMode;

    FoliageType();
};

// A patch of instances of one type, culled as a whole. Its instances are [first, first + count) of the multimesh,
// sorted by lodRank.
struct FoliageChunk
{
    int type;
    int first, count;
    FoliageBounds bounds;       // custom AABB (roots and tips, plus the wind lean): no O(N) rebuild
};

// What the renderer draws this frame.
struct FoliageDraw
{
    int type;
    int lod;
    ModelClass* model;
    int first, count;
    float distance;
};

struct FoliageCullParams
{
    XMFLOAT3 cameraPosition;
    FrustumClass* frustum;      // built with GetMaxDistance() as its far plane
    float pixelsPerMeter;       // screen pixels covered by 1 m at 1 m distance: viewportHeight / (2 tan(fovY / 2))
    float lodThreshold;         // pixels; a LOD is used while its edge error stays below this (Godot: 1)
};

class FoliageSystem
{
public:
    FoliageSystem();

    int AddType(const FoliageType& type);
    int GetTypeCount() const { return (int)m_types.size(); }
    FoliageType& GetType(int index) { return m_types[index]; }
    const FoliageType& GetType(int index) const { return m_types[index]; }

    FoliageMultiMesh& GetMultiMesh() { return m_multiMesh; }
    FoliageWind& GetWind() { return m_wind; }
    const FoliageWind& GetWind() const { return m_wind; }

    static const int MAX_INTERACTORS = 8;
    // Slot 0..MAX_INTERACTORS-1; strength 0 = unused.
    void SetInteractor(int index, const FoliageInteractor& interactor);
    const FoliageInteractor* GetInteractors() const { return m_interactors; }

    // Chunks are kept under a key of the owner's choice, so their visibility state survives other chunks coming and going.
    void SetChunk(uint64_t key, const FoliageChunk& chunk);
    void RemoveChunk(uint64_t key);
    void ClearChunks();
    bool HasChunks() const { return !m_chunks.empty(); }

    // Furthest distance any type can be seen at (the far plane for the frustum test).
    float GetMaxDistance() const;

    // B7-B9: frustum, visibility range, mesh LOD and density for every chunk; appends what to draw, sorted by mesh and
    // then near to far.
    void Cull(const FoliageCullParams& params, std::vector<FoliageDraw>& draws);

    int GetVisibleChunkCount() const { return m_visibleChunks; }
    int GetDrawnInstanceCount() const { return m_drawnInstances; }

private:
    struct ChunkState
    {
        FoliageChunk chunk;
        bool visible;           // last frame (for hysteresis)
    };

    std::vector<FoliageType> m_types;
    std::unordered_map<uint64_t, ChunkState> m_chunks;
    FoliageMultiMesh m_multiMesh;
    FoliageWind m_wind;
    FoliageInteractor m_interactors[MAX_INTERACTORS];
    int m_visibleChunks;
    int m_drawnInstances;
};

#endif
