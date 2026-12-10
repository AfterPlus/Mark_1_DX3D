#pragma once

#include <vector>
#include <memory>
#include <directxmath.h>
#include "Physics/PhysicsFramework.h"
#include "RendererClass.h"
#include "Road.h"

using namespace DirectX;

// The fence posts beside the road, as bodies of the game's Physics::PhysicsWorld.
//
// Post `index` on side -1 / +1 stands at s = index * POST_SPACING. The posts near the car exist in the world as box
// bodies, standing on the terrain and asleep; everything else is only drawn. When the car's chassis touches one, the
// world's solver wakes it (A11 wake-up of neighbours) and resolves the hit like any other contact: the post is knocked
// off the bumper, the car loses a little speed and yaws, and the post tumbles, bounces and slides over the terrain
// until it falls asleep again.
class Fence
{
public:
    Fence();

    void Initialize(Physics::PhysicsWorld* world);
    void Reset();

    // Spawns the posts around carS, forgets the ones behind minS. Returns true if the car knocked a post this frame.
    bool Update(const Road& road, float carS, float minS);

    // Standing posts in [meshStart, meshEnd) and all physical ones.
    void AddDrawItems(std::vector<RenderItem>& items, ModelClass* model, const Road& road, float meshStart, float meshEnd) const;

private:
    struct Post
    {
        int key;            // index * 2 + (side > 0)
        int bodyId;
        std::shared_ptr<Physics::Transform> transform;
        std::shared_ptr<Physics::RigidBody> body;
        float s;
        bool knocked;
    };

    bool HasPost(int key) const;
    bool IsKnocked(int key) const;
    void Spawn(const Road& road, int index, int side);
    void Remove(size_t i);

private:
    Physics::PhysicsWorld* m_world;     // not owned
    std::vector<Post> m_posts;          // the posts that are bodies
    std::vector<int> m_knocked;         // keys of posts knocked out (not drawn standing again)
};
