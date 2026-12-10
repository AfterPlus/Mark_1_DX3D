#include "Fence.h"

using Physics::v3df;

static const float POST_SPACING = 18.0f;
static const float POST_OFFSET = ROAD_HALF_WIDTH + 1.2f;
static const float POST_HALF_WIDTH = 0.15f;         // cube.txt is 2 x 2 x 2: the post is 0.3 x 1.4 x 0.3 m
static const float POST_HALF_HEIGHT = 0.7f;
static const float POST_MASS = 30.0f;               // kg, a wooden post

// Material: wood on grass. Friction combines by MIN, bounce by ADD (PhysicsMaterial).
static const float POST_FRICTION = 0.6f;
static const float POST_BOUNCE = 0.25f;
static const float LINEAR_DAMPING = 0.105f;         // 1/s, added to the world's default (air drag)
static const float ANGULAR_DAMPING = 0.51f;         // 1/s

// Posts within this window around the car are bodies in the world.
static const float SPAWN_BEHIND = 30.0f;
static const float SPAWN_AHEAD = 70.0f;
static const int   MAX_KNOCKED_BODIES = 32;         // oldest knocked post is dropped beyond this

static XMFLOAT3 PostFoot(const Road& road, int index, int side)
{
    float s = (float)index * POST_SPACING;
    float d = (float)side * POST_OFFSET;
    RoadPoint point = road.GetPoint(s);

    return XMFLOAT3(point.x + cosf(point.heading) * d, road.GetSurfaceHeight(s, d), point.z - sinf(point.heading) * d);
}

static int PostKey(int index, int side)
{
    return index * 2 + (side > 0 ? 1 : 0);
}

Fence::Fence()
{
    m_world = nullptr;
}

void Fence::Initialize(Physics::PhysicsWorld* world)
{
    Reset();
    m_world = world;
}

void Fence::Reset()
{
    while(!m_posts.empty())
    {
        Remove(m_posts.size() - 1);
    }

    m_knocked.clear();
}

bool Fence::HasPost(int key) const
{
    for(size_t i=0; i<m_posts.size(); i++)
    {
        if(m_posts[i].key == key)
        {
            return true;
        }
    }

    return false;
}

bool Fence::IsKnocked(int key) const
{
    for(size_t i=0; i<m_knocked.size(); i++)
    {
        if(m_knocked[i] == key)
        {
            return true;
        }
    }

    return false;
}

// A standing post becomes a sleeping box body on the terrain (its foot found by a ray, so it stands exactly on the
// collision surface).
void Fence::Spawn(const Road& road, int index, int side)
{
    Physics::RayHit hit;
    Physics::PhysicsMaterial material;
    Post post;
    XMFLOAT3 foot;
    float heading;

    foot = PostFoot(road, index, side);

    if(m_world->RayCast(v3df(foot.x, foot.y + 5.0f, foot.z), v3df(0.0f, -1.0f, 0.0f), 20.0f, hit) &&
       hit.body && hit.body->GetMode() == Physics::BodyMode::Static)
    {
        foot.y = hit.position.y;
    }

    post.key = PostKey(index, side);
    post.s = (float)index * POST_SPACING;
    post.knocked = false;
    post.transform = std::make_shared<Physics::Transform>();
    post.body = std::make_shared<Physics::RigidBody>(post.transform);

    heading = road.GetPoint(post.s).heading;

    Physics::RigidBody& body = *post.body;
    body.SetMass(POST_MASS);
    body.SetDamping(LINEAR_DAMPING, ANGULAR_DAMPING);
    body.SetContinuousCollisionDetection(true);
    body.SetOrientation(cosf(heading * 0.5f), 0.0f, sinf(heading * 0.5f), 0.0f);
    body.SetPosition(foot.x, foot.y + POST_HALF_HEIGHT + 0.01f, foot.z);
    body.SetVelocity(0.0f, 0.0f, 0.0f);
    body.SetRotation(0.0f, 0.0f, 0.0f);
    body.CalculateDerivedData();

    material.friction = POST_FRICTION;
    material.bounce = POST_BOUNCE;
    body.SetMaterial(material);

    post.bodyId = m_world->AddBody(post.body);
    m_world->AddShape(post.bodyId, std::make_shared<Physics::BoxShape>(v3df(POST_HALF_WIDTH, POST_HALF_HEIGHT, POST_HALF_WIDTH)));

    // Standing in the ground until something touches it.
    body.SetActive(false);

    m_posts.push_back(post);
}

void Fence::Remove(size_t i)
{
    if(m_world)
    {
        m_world->RemoveBody(m_posts[i].bodyId);
    }

    m_posts.erase(m_posts.begin() + i);
}

bool Fence::Update(const Road& road, float carS, float minS)
{
    int index, first, last, side, knockedBodies;
    bool hit = false;

    if(!m_world)
    {
        return false;
    }

    // A post that woke up was hit (by the car, or by another post the car sent flying).
    for(size_t i=0; i<m_posts.size(); i++)
    {
        if(!m_posts[i].knocked && m_posts[i].body->GetActive())
        {
            m_posts[i].knocked = true;
            m_knocked.push_back(m_posts[i].key);
            hit = true;
        }
    }

    // Forget what the car has left behind, posts that fell off the world, and the oldest knocked ones if too many.
    for(size_t i=m_posts.size(); i-- > 0; )
    {
        bool behind = m_posts[i].s < (m_posts[i].knocked ? minS : carS - SPAWN_BEHIND - POST_SPACING);
        bool lost = m_posts[i].body->GetPosition().y < road.GetSurfaceHeight(m_posts[i].s, 0.0f) - 50.0f;

        if(behind || lost)
        {
            Remove(i);
        }
    }

    knockedBodies = 0;
    for(size_t i=m_posts.size(); i-- > 0; )
    {
        if(m_posts[i].knocked && ++knockedBodies > MAX_KNOCKED_BODIES)
        {
            Remove(i);
        }
    }

    for(size_t i=m_knocked.size(); i-- > 0; )
    {
        if((float)(m_knocked[i] >> 1) * POST_SPACING < minS - POST_SPACING)
        {
            m_knocked.erase(m_knocked.begin() + i);
        }
    }

    // Knocked posts keep their road distance up to date (search hint and the clean-up above).
    for(size_t i=0; i<m_posts.size(); i++)
    {
        if(m_posts[i].knocked)
        {
            v3df position = m_posts[i].body->GetPosition();
            m_posts[i].s = road.Project(position.x, position.z, m_posts[i].s).s;
        }
    }

    // Standing posts around the car become bodies.
    first = (int)ceilf(fmaxf(carS - SPAWN_BEHIND, road.GetMinS()) / POST_SPACING);
    last = (int)floorf(fminf(carS + SPAWN_AHEAD, road.GetMaxS()) / POST_SPACING);

    for(index=first; index<=last; index++)
    {
        for(side=-1; side<=1; side+=2)
        {
            int key = PostKey(index, side);

            if(!IsKnocked(key) && !HasPost(key))
            {
                Spawn(road, index, side);
            }
        }
    }

    return hit;
}

void Fence::AddDrawItems(std::vector<RenderItem>& items, ModelClass* model, const Road& road, float meshStart, float meshEnd) const
{
    RenderItem item;
    XMFLOAT3 foot;
    XMMATRIX world;
    int index, side, key;

    item.model = model;

    // Standing posts that are not bodies right now.
    for(index=(int)ceilf(meshStart / POST_SPACING); (float)index * POST_SPACING < meshEnd; index++)
    {
        for(side=-1; side<=1; side+=2)
        {
            key = PostKey(index, side);

            if(IsKnocked(key) || HasPost(key))
            {
                continue;
            }

            foot = PostFoot(road, index, side);

            world = XMMatrixScaling(POST_HALF_WIDTH, POST_HALF_HEIGHT, POST_HALF_WIDTH) *
                    XMMatrixRotationY(road.GetPoint((float)index * POST_SPACING).heading) *
                    XMMatrixTranslation(foot.x, foot.y + POST_HALF_HEIGHT, foot.z);

            XMStoreFloat4x4(&item.world, world);
            items.push_back(item);
        }
    }

    // Bodies wherever the physics has them.
    for(size_t i=0; i<m_posts.size(); i++)
    {
        Physics::Quaternion orientation = m_posts[i].body->GetOrientation();
        v3df position = m_posts[i].body->GetPosition();

        world = XMMatrixScaling(POST_HALF_WIDTH, POST_HALF_HEIGHT, POST_HALF_WIDTH) *
                XMMatrixRotationQuaternion(XMVectorSet(orientation.i, orientation.j, orientation.k, orientation.r)) *
                XMMatrixTranslation(position.x, position.y, position.z);

        XMStoreFloat4x4(&item.world, world);
        items.push_back(item);
    }
}
