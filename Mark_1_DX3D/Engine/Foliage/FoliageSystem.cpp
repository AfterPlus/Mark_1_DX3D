#include <algorithm>
#include <math.h>
#include <DirectXPackedVector.h>
#include "FoliageSystem.h"

using namespace DirectX::PackedVector;

static_assert(sizeof(FoliageInstancePacked) == 28, "FoliageInstancePacked must match the input layout in FoliageShaderClass");

static unsigned int ToUnorm8(float value)
{
    if(value <= 0.0f)
    {
        return 0;
    }

    if(value >= 1.0f)
    {
        return 255;
    }

    return (unsigned int)(value * 255.0f + 0.5f);
}

FoliageInstancePacked PackFoliageInstance(const FoliageInstance& instance)
{
    FoliageInstancePacked packed;

    packed.position = instance.position;
    packed.yaw = instance.yaw;
    packed.shape[0] = XMConvertFloatToHalf(instance.height);
    packed.shape[1] = XMConvertFloatToHalf(instance.width);
    packed.shape[2] = XMConvertFloatToHalf(instance.phase);
    packed.shape[3] = XMConvertFloatToHalf(instance.lodRank);

    // Tints go up to 2 (dry grass is brighter than the texture), so they are stored halved.
    packed.tintStiffness = ToUnorm8(instance.tint.x * 0.5f) |
                           (ToUnorm8(instance.tint.y * 0.5f) << 8) |
                           (ToUnorm8(instance.tint.z * 0.5f) << 16) |
                           (ToUnorm8(instance.stiffness) << 24);

    return packed;
}

#pragma region MultiMesh
FoliageMultiMesh::FoliageMultiMesh()
{
    m_dirtyCount = 0;
    m_visibleInstances = -1;
    m_generation = 0;
}

void FoliageMultiMesh::Resize(int instanceCount)
{
    if(instanceCount < 0)
    {
        instanceCount = 0;
    }

    if(instanceCount == (int)m_data.size())
    {
        return;
    }

    FoliageInstancePacked empty = {};
    m_data.resize((size_t)instanceCount, empty);
    m_dirtyRegions.assign((size_t)((instanceCount + DIRTY_REGION_SIZE - 1) / DIRTY_REGION_SIZE), 0);
    m_dirtyCount = 0;
    m_generation++;
}

void FoliageMultiMesh::MarkDirty(int first, int count)
{
    int region, lastRegion;

    if(count <= 0)
    {
        return;
    }

    lastRegion = (first + count - 1) / DIRTY_REGION_SIZE;

    for(region = first / DIRTY_REGION_SIZE; region <= lastRegion; region++)
    {
        if(!m_dirtyRegions[region])
        {
            m_dirtyRegions[region] = 1;
            m_dirtyCount++;
        }
    }
}

void FoliageMultiMesh::SetInstance(int index, const FoliageInstance& instance)
{
    if(index < 0 || index >= (int)m_data.size())
    {
        return;
    }

    m_data[index] = PackFoliageInstance(instance);
    MarkDirty(index, 1);
}

void FoliageMultiMesh::SetInstances(int first, const FoliageInstance* instances, int count)
{
    int i;

    if(first < 0 || count <= 0)
    {
        return;
    }

    if(first + count > (int)m_data.size())
    {
        count = (int)m_data.size() - first;
    }

    for(i=0; i<count; i++)
    {
        m_data[first + i] = PackFoliageInstance(instances[i]);
    }

    MarkDirty(first, count);
}

void FoliageMultiMesh::SetBuffer(const FoliageInstance* instances, int count)
{
    Resize(count);
    SetInstances(0, instances, count);
}

void FoliageMultiMesh::CollectUploads(std::vector<FoliageRange>& out) const
{
    FoliageRange range;
    int visible, visibleRegions, region, start;

    out.clear();

    if(m_dirtyCount == 0)
    {
        return;
    }

    visible = GetVisibleInstances();
    visibleRegions = (visible + DIRTY_REGION_SIZE - 1) / DIRTY_REGION_SIZE;

    // Fewer, larger transfers win.
    if(m_dirtyCount > MAX_SEPARATE_REGIONS || m_dirtyCount > visibleRegions / 2)
    {
        range.first = 0;
        range.count = visible;
        if(range.count > 0)
        {
            out.push_back(range);
        }
        return;
    }

    // Runs of neighbouring dirty regions go up as one transfer.
    region = 0;
    while(region < visibleRegions)
    {
        if(!m_dirtyRegions[region])
        {
            region++;
            continue;
        }

        start = region;
        while(region < visibleRegions && m_dirtyRegions[region])
        {
            region++;
        }

        range.first = start * DIRTY_REGION_SIZE;
        range.count = (std::min)(region * DIRTY_REGION_SIZE, visible) - range.first;
        if(range.count > 0)
        {
            out.push_back(range);
        }
    }
}

void FoliageMultiMesh::ClearDirty()
{
    std::fill(m_dirtyRegions.begin(), m_dirtyRegions.end(), (unsigned char)0);
    m_dirtyCount = 0;
}
#pragma endregion

#pragma region System
FoliageType::FoliageType()
{
    int i;

    for(i=0; i<MAX_LODS; i++)
    {
        lods[i].model = nullptr;
        lods[i].edgeLength = 0.0f;
    }

    lodCount = 0;
    lodBias = 1.0f;
    lodDistance = 30.0f;
    lodMinKeep = 0.1f;
    visibilityBegin = 0.0f;
    visibilityBeginMargin = 0.0f;
    visibilityEnd = 0.0f;
    visibilityEndMargin = 0.0f;
    fadeMode = FoliageFadeMode::Self;
}

FoliageSystem::FoliageSystem()
{
    m_wind.direction = XMFLOAT2(1.0f, 0.0f);
    m_wind.strength = 0.0f;
    m_wind.speed = 1.0f;
    m_wind.time = 0.0f;
    m_wind.lodMaxWiden = 1.0f;

    for(int i=0; i<MAX_INTERACTORS; i++)
    {
        m_interactors[i].position = XMFLOAT3(0.0f, 0.0f, 0.0f);
        m_interactors[i].radius = 1.0f;
        m_interactors[i].strength = 0.0f;
    }

    m_visibleChunks = 0;
    m_drawnInstances = 0;
}

int FoliageSystem::AddType(const FoliageType& type)
{
    m_types.push_back(type);
    return (int)m_types.size() - 1;
}

void FoliageSystem::SetChunk(uint64_t key, const FoliageChunk& chunk)
{
    std::unordered_map<uint64_t, ChunkState>::iterator it = m_chunks.find(key);

    if(it == m_chunks.end())
    {
        ChunkState state;
        state.chunk = chunk;
        state.visible = false;
        m_chunks[key] = state;
    }
    else
    {
        it->second.chunk = chunk;
    }
}

void FoliageSystem::RemoveChunk(uint64_t key)
{
    m_chunks.erase(key);
}

void FoliageSystem::ClearChunks()
{
    m_chunks.clear();
}

float FoliageSystem::GetMaxDistance() const
{
    float furthest = 0.0f;
    size_t i;

    for(i=0; i<m_types.size(); i++)
    {
        if(m_types[i].visibilityEnd <= 0.0f)
        {
            return 100000.0f;
        }

        furthest = (std::max)(furthest, m_types[i].visibilityEnd + m_types[i].visibilityEndMargin);
    }

    return furthest > 0.0f ? furthest : 100000.0f;
}

// Godot's _visibility_range_check. With fading the whole margin zone is drawn (the shader dithers it out); without
// fading the margin is applied in the direction that keeps the last frame's answer, so it does not flicker.
static bool InVisibilityRange(const FoliageType& type, float distance, bool wasVisible)
{
    float limit;

    if(type.fadeMode == FoliageFadeMode::Self)
    {
        if(type.visibilityEnd > 0.0f && distance > type.visibilityEnd + type.visibilityEndMargin)
        {
            return false;
        }

        if(type.visibilityBegin > 0.0f && distance < type.visibilityBegin - type.visibilityBeginMargin)
        {
            return false;
        }

        return true;
    }

    if(type.visibilityEnd > 0.0f)
    {
        limit = wasVisible ? type.visibilityEnd + type.visibilityEndMargin : type.visibilityEnd - type.visibilityEndMargin;
        if(distance > limit)
        {
            return false;
        }
    }

    if(type.visibilityBegin > 0.0f)
    {
        limit = wasVisible ? type.visibilityBegin - type.visibilityBeginMargin : type.visibilityBegin + type.visibilityBeginMargin;
        if(distance < limit)
        {
            return false;
        }
    }

    return true;
}

void FoliageSystem::Cull(const FoliageCullParams& params, std::vector<FoliageDraw>& draws)
{
    std::unordered_map<uint64_t, ChunkState>::iterator it;
    FoliageDraw draw;
    XMFLOAT3 center, half, nearest;
    float dx, dy, dz, distance, keep, screenSize;
    int lod, i, visibleLimit;

    m_visibleChunks = 0;
    m_drawnInstances = 0;
    visibleLimit = m_multiMesh.GetVisibleInstances();

    for(it = m_chunks.begin(); it != m_chunks.end(); ++it)
    {
        ChunkState& state = it->second;
        const FoliageChunk& chunk = state.chunk;

        if(chunk.count <= 0 || chunk.type < 0 || chunk.type >= (int)m_types.size() || chunk.first + chunk.count > visibleLimit)
        {
            state.visible = false;
            continue;
        }

        const FoliageType& type = m_types[chunk.type];
        if(type.lodCount <= 0 || !type.lods[0].model)
        {
            state.visible = false;
            continue;
        }

        // Distance from the camera to the nearest point of the chunk's box (B8 / B9).
        nearest.x = (std::max)(chunk.bounds.minimum.x, (std::min)(params.cameraPosition.x, chunk.bounds.maximum.x));
        nearest.y = (std::max)(chunk.bounds.minimum.y, (std::min)(params.cameraPosition.y, chunk.bounds.maximum.y));
        nearest.z = (std::max)(chunk.bounds.minimum.z, (std::min)(params.cameraPosition.z, chunk.bounds.maximum.z));
        dx = nearest.x - params.cameraPosition.x;
        dy = nearest.y - params.cameraPosition.y;
        dz = nearest.z - params.cameraPosition.z;
        distance = sqrtf(dx * dx + dy * dy + dz * dz);

        if(!InVisibilityRange(type, distance, state.visible))
        {
            state.visible = false;
            continue;
        }

        // B7: the chunk's AABB against the view frustum.
        center = XMFLOAT3((chunk.bounds.minimum.x + chunk.bounds.maximum.x) * 0.5f,
                          (chunk.bounds.minimum.y + chunk.bounds.maximum.y) * 0.5f,
                          (chunk.bounds.minimum.z + chunk.bounds.maximum.z) * 0.5f);
        half = XMFLOAT3(chunk.bounds.maximum.x - center.x, chunk.bounds.maximum.y - center.y, chunk.bounds.maximum.z - center.z);

        if(params.frustum && !params.frustum->CheckRectangle(center.x, center.y, center.z, half.x, half.y, half.z))
        {
            // Out of view is not out of range: keep the hysteresis state.
            continue;
        }

        state.visible = true;

        // B9: the coarsest LOD whose simplification error still projects below the threshold.
        lod = 0;
        for(i=0; i<type.lodCount; i++)
        {
            if(!type.lods[i].model)
            {
                break;
            }

            screenSize = type.lods[i].edgeLength * params.pixelsPerMeter * type.lodBias / (std::max)(distance, 0.01f);
            if(screenSize > params.lodThreshold)
            {
                break;
            }

            lod = i;
        }

        // B6: density by distance - the instances are sorted by rank, so the kept share is a prefix.
        keep = FoliageKeepShare(distance, type.lodDistance, type.lodMinKeep);

        draw.type = chunk.type;
        draw.lod = lod;
        draw.model = type.lods[lod].model;
        draw.first = chunk.first;
        draw.count = (int)ceilf((float)chunk.count * keep);
        draw.distance = distance;

        if(draw.count > chunk.count)
        {
            draw.count = chunk.count;
        }

        if(draw.count <= 0)
        {
            continue;
        }

        draws.push_back(draw);
        m_visibleChunks++;
        m_drawnInstances += draw.count;
    }

    // B11: one mesh / material bind per type and LOD, near to far inside it so the depth test rejects more hidden blades.
    std::sort(draws.begin(), draws.end(), [](const FoliageDraw& a, const FoliageDraw& b)
    {
        if(a.type != b.type)
        {
            return a.type < b.type;
        }

        if(a.lod != b.lod)
        {
            return a.lod < b.lod;
        }

        return a.distance < b.distance;
    });
}
#pragma endregion

void FoliageSystem::SetInteractor(int index, const FoliageInteractor& interactor)
{
    if(index >= 0 && index < MAX_INTERACTORS)
    {
        m_interactors[index] = interactor;
    }
}
