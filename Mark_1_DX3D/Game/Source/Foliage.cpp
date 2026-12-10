#include <stdio.h>
#include <algorithm>
#include "Foliage.h"

static const char* GRASS_TEXTURE_FILE = "Resources/Grass/Texture/Grass_BaseColor_Alpha.tga";

// Grass is placed in 1 m cells along the road; each cell and side gets its own random numbers.
static const float CELL_LENGTH = 1.0f;
static const int   CHUNK_CELLS = 16;            // a chunk is this many cells long
static const float CHUNK_LENGTH = CELL_LENGTH * CHUNK_CELLS;
static const float EDGE_GAP = 1.5f;             // bare strip between the road edge and the first grass
static const float FIELD_WIDTH = 90.0f;         // how far out from the road the grass goes (the ground ends 93 m past the road edge)
static const float FIELD_FALLOFF = 1.3f;        // > 1 = denser near the road, thinner further out
static const float ROOT_SINK = 0.03f;           // pushes roots a little into the ground so none float on slopes

// Chunk bands, in metres past the road edge: [0, 10), [10, 35), [35, ...).
static const float BAND_EDGES[2] = { 10.0f, 35.0f };

// Wind.
static const float WIND_ANGLE = 0.6f;           // radians from +X; the direction drifts slowly around it
static const float WIND_ANGLE_DRIFT = 0.35f;
static const float WIND_STRENGTH = 0.28f;
static const float WIND_SPEED = 1.8f;

// Far grass shrinks away between these distances from the camera. The grass is placed up to GRASS_AHEAD (DrivingGame.cpp)
// metres in front of the car, and the camera is ~9 m behind the car, so VISIBILITY_END + VISIBILITY_MARGIN must stay below
// GRASS_AHEAD + 9.
// The grass dithers out over [VISIBILITY_END - VISIBILITY_MARGIN, VISIBILITY_END + VISIBILITY_MARGIN] (290 .. 360 m).
static const float VISIBILITY_END = 325.0f;
static const float VISIBILITY_MARGIN = 35.0f;

// Level of detail: past a model's lodDistance only (lodDistance / distance)^2 of its instances are drawn, never less
// than the model's lodMinKeep, and the ones left are made up to LOD_MAX_WIDEN times wider to fill the gaps.
static const float LOD_MAX_WIDEN = 3.0f;

// The car pushes the grass aside: three circles along its body (it is drawn ~6 m long, ~2.7 m wide) ...
static const float CAR_PUSH_RADIUS = 2.1f;
static const float CAR_PUSH_SPACING = 1.9f;     // metres between the circles along the nose
// ... and leaves a trail of flattened grass that springs back up over TRAIL_RECOVER seconds.
static const float TRAIL_SPACING = 2.5f;
static const float TRAIL_RADIUS = 1.9f;
static const float TRAIL_RECOVER = 3.5f;

// Small integer hash -> well-mixed bits. Same input, same output, on every run.
static unsigned int Hash(unsigned int x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;

    return x;
}

// A random sequence seeded by one cell of road.
struct CellRandom
{
    unsigned int state;

    float Next()            // 0..1
    {
        state = Hash(state + 0x9e3779b9U);
        return (float)(state & 0xffffff) / (float)0x1000000;
    }

    float Range(float low, float high)
    {
        return low + (high - low) * Next();
    }
};

// Smooth 0..1 pattern over the land, used for patches (thick / thin grass, green / dry).
static float Patch(float s, float d, float scale, float offset)
{
    float value = sinf(s * 0.09f * scale + offset) * cosf(s * 0.031f * scale - d * 0.13f * scale + offset * 1.7f) +
                  0.5f * sinf(d * 0.07f * scale + s * 0.05f * scale + offset * 0.3f);

    return value * (1.0f / 3.0f) + 0.5f;
}

static float Lerp(float a, float b, float t)
{
    return a + (b - a) * t;
}

static bool ByLodRank(const FoliageInstance& a, const FoliageInstance& b)
{
    return a.lodRank < b.lodRank;
}

Foliage::Foliage()
{
    // name, tufts per metre per side, height range (m), width scale range, LOD distance (m), LOD min share.
    // Clumps are ~10x the triangles of a blade, so they thin out closer and almost vanish far away; the cheap blades
    // carry the far field.
    GrassType types[TYPE_COUNT] =
    {
        { "grass_clump_01",  60.0f, 0.35f, 0.85f, 0.8f, 1.3f, 14.0f, 0.01f, nullptr },
        { "grass_clump_02",  60.0f, 0.30f, 0.75f, 0.8f, 1.3f, 14.0f, 0.01f, nullptr },
        { "grass_clump_03",  60.0f, 0.40f, 0.95f, 0.8f, 1.2f, 14.0f, 0.01f, nullptr },
        { "grass_blade_01", 200.0f, 0.30f, 0.90f, 0.8f, 1.6f, 35.0f, 0.1f, nullptr },
        { "grass_blade_02", 160.0f, 0.25f, 0.75f, 0.8f, 1.6f, 35.0f, 0.1f, nullptr },
        { "grass_blade_03", 120.0f, 0.35f, 1.10f, 0.8f, 1.6f, 35.0f, 0.1f, nullptr },
    };
    int i;

    for(i=0; i<TYPE_COUNT; i++)
    {
        m_types[i] = types[i];
    }

    m_textureLoaded = false;
    m_ready = false;
    m_slotSize = 0;
    m_time = 0.0f;
    m_trailNext = 0;

    for(i=0; i<TRAIL_POINTS; i++)
    {
        m_trail[i] = XMFLOAT3(0.0f, -1e6f, 0.0f);
        m_trailStrength[i] = 0.0f;
    }
}

bool Foliage::Initialize(RendererClass* renderer)
{
    ID3D11Device* device = renderer->GetDirect3D()->GetDevice();
    ID3D11DeviceContext* context = renderer->GetDirect3D()->GetDeviceContext();
    char filename[256];
    int i, loaded;

    strcpy_s(filename, GRASS_TEXTURE_FILE);

    m_textureLoaded = m_texture.Initialize(device, context, filename);
    if(!m_textureLoaded)
    {
        return false;
    }

    // Every model shares the one grass texture.
    loaded = 0;
    m_slotSize = 0;

    for(i=0; i<TYPE_COUNT; i++)
    {
        sprintf_s(filename, "Resources/Models/%s.txt", m_types[i].name);

        m_types[i].model = new ModelClass;

        if(!m_types[i].model->InitializeShared(device, filename, m_texture.GetTexture()))
        {
            // Not fatal: the other kinds of grass still grow.
            delete m_types[i].model;
            m_types[i].model = nullptr;
        }
        else
        {
            loaded++;

            // A cell places at most density rounded up of each model.
            m_slotSize += ((int)m_types[i].density + 1) * CHUNK_CELLS;
        }

        // One engine foliage type per model, in the same order (type index = model index). A single LOD: the tufts
        // are a handful of triangles, the density thinning does the far-field work.
        {
            ::FoliageType type;

            type.lods[0].model = m_types[i].model;
            type.lods[0].edgeLength = 0.0f;
            type.lodCount = m_types[i].model ? 1 : 0;
            type.lodDistance = m_types[i].lodDistance;
            type.lodMinKeep = m_types[i].lodMinKeep;
            type.visibilityEnd = VISIBILITY_END;
            type.visibilityEndMargin = VISIBILITY_MARGIN;
            type.fadeMode = FoliageFadeMode::Self;

            m_system.AddType(type);
        }
    }

    m_ready = loaded > 0;

    Update(0.0f, XMFLOAT3(0.0f, -1e6f, 0.0f), 0.0f);

    return m_ready;
}

void Foliage::Shutdown()
{
    int i;

    m_chunks.clear();
    m_freeSlots.clear();
    m_system = FoliageSystem();

    for(i=0; i<TYPE_COUNT; i++)
    {
        if(m_types[i].model)
        {
            m_types[i].model->Shutdown();
            delete m_types[i].model;
            m_types[i].model = nullptr;
        }
    }

    if(m_textureLoaded)
    {
        m_texture.Shutdown();
        m_textureLoaded = false;
    }

    m_ready = false;
}

void Foliage::Rebuild(const Road& road, float startS, float endS, const GroundHeight& groundHeight)
{
    std::map<int, Chunk>::iterator it;
    int firstSlice, lastSlice, slice, side, key;

    if(!m_ready)
    {
        return;
    }

    // Only whole chunks of road that exists.
    if(startS < road.GetMinS())
    {
        startS = road.GetMinS();
    }

    if(endS > road.GetMaxS())
    {
        endS = road.GetMaxS();
    }

    firstSlice = (int)ceilf(startS / CHUNK_LENGTH);
    lastSlice = (int)floorf(endS / CHUNK_LENGTH) - 1;

    // Drop what is out of range ...
    for(it = m_chunks.begin(); it != m_chunks.end(); )
    {
        slice = (it->first >= 0 ? it->first : it->first - 1) / 2;

        if(slice < firstSlice || slice > lastSlice)
        {
            RemoveSystemChunks(it->first);
            m_freeSlots.push_back(it->second.slot);
            it = m_chunks.erase(it);
        }
        else
        {
            ++it;
        }
    }

    // ... and build what is new.
    for(slice=firstSlice; slice<=lastSlice; slice++)
    {
        for(side=-1; side<=1; side+=2)
        {
            key = slice * 2 + (side > 0 ? 1 : 0);

            if(m_chunks.find(key) == m_chunks.end())
            {
                Chunk& chunk = m_chunks[key];

                chunk.slot = AllocateSlot();
                BuildChunk(road, groundHeight, slice, side, chunk);
                AddSystemChunks(key, chunk);
            }
        }
    }
}

// A free slot of the multimesh, or a new one at the end (a resize: the renderer uploads everything once).
int Foliage::AllocateSlot()
{
    int slot;

    if(!m_freeSlots.empty())
    {
        slot = m_freeSlots.back();
        m_freeSlots.pop_back();
        return slot;
    }

    slot = m_system.GetMultiMesh().GetInstanceCount() / m_slotSize;
    m_system.GetMultiMesh().Resize((slot + 1) * m_slotSize);

    return slot;
}

void Foliage::BuildChunk(const Road& road, const GroundHeight& groundHeight, int slice, int side, Chunk& chunk)
{
    XMFLOAT3 low, high;
    float grow;
    float top;
    int cell, band, type, next;
    size_t i;

    for(band=0; band<BAND_COUNT; band++)
    {
        for(type=0; type<TYPE_COUNT; type++)
        {
            m_build[band][type].clear();
        }
    }

    for(cell=slice * CHUNK_CELLS; cell<(slice + 1) * CHUNK_CELLS; cell++)
    {
        PlaceCell(road, groundHeight, cell, side);
    }

    next = chunk.slot * m_slotSize;

    for(band=0; band<BAND_COUNT; band++)
    {
        low = XMFLOAT3(1e9f, 1e9f, 1e9f);
        high = XMFLOAT3(-1e9f, -1e9f, -1e9f);
        top = 0.0f;

        for(type=0; type<TYPE_COUNT; type++)
        {
            std::vector<FoliageInstance>& list = m_build[band][type];

            // Lowest rank first: the renderer draws the first N of a chunk when it thins it out.
            std::sort(list.begin(), list.end(), ByLodRank);

            // Into the chunk's slot.
            chunk.first[band][type] = next;
            chunk.count[band][type] = (int)list.size();
            if(!list.empty())
            {
                // Packed into the multimesh; only the touched 512-instance regions go to the GPU.
                m_system.GetMultiMesh().SetInstances(next, list.data(), (int)list.size());
            }
            next += (int)list.size();

            for(i=0; i<list.size(); i++)
            {
                low.x = min(low.x, list[i].position.x);
                low.y = min(low.y, list[i].position.y);
                low.z = min(low.z, list[i].position.z);
                high.x = max(high.x, list[i].position.x);
                high.y = max(high.y, list[i].position.y);
                high.z = max(high.z, list[i].position.z);
                top = max(top, list[i].height);
            }
        }

        if(low.x > high.x)
        {
            chunk.bounds[band].minimum = XMFLOAT3(0.0f, 0.0f, 0.0f);
            chunk.bounds[band].maximum = XMFLOAT3(0.0f, 0.0f, 0.0f);
            continue;
        }

        // Custom AABB (B7): the roots' box, raised by the tallest tuft and grown by the widest (LOD-widened) tuft and
        // the wind lean.
        high.y += top;
        grow = top * LOD_MAX_WIDEN;

        chunk.bounds[band].minimum = XMFLOAT3(low.x - grow, low.y - grow, low.z - grow);
        chunk.bounds[band].maximum = XMFLOAT3(high.x + grow, high.y + grow, high.z + grow);
    }
}

// The grass of one 1 m cell of road on one side (-1 = left, +1 = right).
void Foliage::PlaceCell(const Road& road, const GroundHeight& groundHeight, int cell, int side)
{
    FoliageInstance instance;
    CellRandom random;
    RoadPoint point;
    float s, edge, d, patch, dryness, count, shade;
    int type, n, copies, band;

    random.state = Hash((unsigned int)cell * 2U + (side > 0 ? 1U : 0U));

    for(type=0; type<TYPE_COUNT; type++)
    {
        if(!m_types[type].model)
        {
            continue;
        }

        // Whole tufts plus a chance of one more for the fraction.
        count = m_types[type].density;
        copies = (int)count;
        if(random.Next() < count - (float)copies)
        {
            copies++;
        }

        for(n=0; n<copies; n++)
        {
            s = ((float)cell + random.Next()) * CELL_LENGTH;
            edge = EDGE_GAP + FIELD_WIDTH * powf(random.Next(), FIELD_FALLOFF);     // metres past the road edge
            d = ROAD_HALF_WIDTH + edge;

            // Patches of thick and thin grass: thin patches drop some tufts and keep the rest shorter.
            patch = Patch(s, d * (float)side, 1.0f, 0.0f);
            if(random.Next() > 0.55f + 0.45f * patch)
            {
                continue;
            }

            point = road.GetPoint(s);
            d *= (float)side;

            instance.position = XMFLOAT3(point.x + cosf(point.heading) * d,
                                         groundHeight(s, d) - ROOT_SINK,
                                         point.z - sinf(point.heading) * d);

            instance.yaw = random.Range(0.0f, XM_2PI);
            instance.height = random.Range(m_types[type].minHeight, m_types[type].maxHeight) * (0.75f + 0.4f * patch);
            instance.width = random.Range(m_types[type].minWidth, m_types[type].maxWidth);
            instance.phase = random.Range(0.0f, XM_2PI);
            instance.stiffness = random.Range(0.7f, 1.0f);

            // Colour: a little random variation per tuft, and larger dry (yellow) areas.
            dryness = Patch(s, d, 0.6f, 4.0f);
            dryness = dryness * dryness * 0.7f;
            shade = random.Range(0.85f, 1.1f);

            instance.tint = XMFLOAT3(Lerp(random.Range(0.9f, 1.05f), 1.3f, dryness) * shade,
                                     Lerp(random.Range(0.95f, 1.1f), 1.1f, dryness) * shade,
                                     Lerp(random.Range(0.85f, 1.0f), 0.55f, dryness) * shade);

            instance.lodRank = random.Next();

            band = edge < BAND_EDGES[0] ? 0 : (edge < BAND_EDGES[1] ? 1 : 2);

            m_build[band][type].push_back(instance);
        }
    }
}

uint64_t Foliage::SystemChunkKey(int key, int band, int type)
{
    return ((uint64_t)(uint32_t)key << 16) | ((uint64_t)band << 8) | (uint64_t)type;
}

// The engine's chunks: one per chunk, band and model. Small; the instances stay in place in the multimesh.
void Foliage::AddSystemChunks(int key, const Chunk& chunk)
{
    FoliageChunk entry;
    int band, type;

    for(band=0; band<BAND_COUNT; band++)
    {
        for(type=0; type<TYPE_COUNT; type++)
        {
            if(chunk.count[band][type] == 0)
            {
                continue;
            }

            entry.type = type;
            entry.first = chunk.first[band][type];
            entry.count = chunk.count[band][type];
            entry.bounds = chunk.bounds[band];

            m_system.SetChunk(SystemChunkKey(key, band, type), entry);
        }
    }
}

void Foliage::RemoveSystemChunks(int key)
{
    int band, type;

    for(band=0; band<BAND_COUNT; band++)
    {
        for(type=0; type<TYPE_COUNT; type++)
        {
            m_system.RemoveChunk(SystemChunkKey(key, band, type));
        }
    }
}

void Foliage::Update(float dt, const XMFLOAT3& carPosition, float carHeading)
{
    FoliageInteractor interactor;
    const XMFLOAT3& last = m_trail[(m_trailNext + TRAIL_POINTS - 1) % TRAIL_POINTS];
    float angle, dx, dz;
    int i;

    m_time += dt;

    angle = WIND_ANGLE + WIND_ANGLE_DRIFT * sinf(m_time * 0.04f);

    FoliageWind& wind = m_system.GetWind();

    wind.direction = XMFLOAT2(cosf(angle), sinf(angle));
    wind.strength = WIND_STRENGTH;
    wind.speed = WIND_SPEED;
    wind.time = m_time;
    wind.lodMaxWiden = LOD_MAX_WIDEN;

    // The car: slots 0..2, front / middle / back of the body.
    for(i=0; i<3; i++)
    {
        float along = (float)(i - 1) * CAR_PUSH_SPACING;

        interactor.position = XMFLOAT3(carPosition.x + sinf(carHeading) * along, carPosition.y, carPosition.z + cosf(carHeading) * along);
        interactor.radius = CAR_PUSH_RADIUS;
        interactor.strength = 1.0f;
        m_system.SetInteractor(i, interactor);
    }

    // The trail: a new point every TRAIL_SPACING metres, each fading as the grass springs back.
    dx = carPosition.x - last.x;
    dz = carPosition.z - last.z;
    if(dx * dx + dz * dz > TRAIL_SPACING * TRAIL_SPACING)
    {
        m_trail[m_trailNext] = carPosition;
        m_trailStrength[m_trailNext] = 1.0f;
        m_trailNext = (m_trailNext + 1) % TRAIL_POINTS;
    }

    for(i=0; i<TRAIL_POINTS; i++)
    {
        m_trailStrength[i] = fmaxf(0.0f, m_trailStrength[i] - dt / TRAIL_RECOVER);

        interactor.position = m_trail[i];
        interactor.radius = TRAIL_RADIUS;
        interactor.strength = m_trailStrength[i] * m_trailStrength[i] * 0.85f;
        m_system.SetInteractor(3 + i, interactor);
    }
}

FoliageSystem* Foliage::GetSystem()
{
    return m_ready ? &m_system : nullptr;
}
