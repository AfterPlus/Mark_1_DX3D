#pragma once

#include <vector>
#include <memory>
#include "Game.h"
#include "CameraClass.h"
#include "ModelClass.h"
#include "Car.h"
#include "Road.h"
#include "DriftScore.h"
#include "Foliage.h"
#include "Fence.h"
#include "Physics/PhysicsFramework.h"

// Drift Horizon: an endless winding road, a car that steers across it and slides in the bends.
class DrivingGame : public Game
{
public:
    DrivingGame();
    ~DrivingGame();

    bool Initialize(RendererClass* renderer, HWND hwnd) override;
    void Shutdown() override;
    bool Update(float dt, InputClass* input) override;
    bool Render() override;
    bool GetHudLine(int index, char* text, int size) override;

private:
    bool RebuildMeshes(float meshStart);
    void AddStrip(std::vector<ModelClass::MeshVertex>& vertices, float meshStart, float lateralA, float lateralB, int lateralCells, float tile, bool fullWidthTexture = false);
    void SurfacePoint(float s, float lateral, XMFLOAT3& position, XMFLOAT3& normal) const;
    float GroundMeshHeight(float s, float lateral) const;
    void BuildDrawList(float meshStart);
    void Restart();
    void UpdateCamera(float dt);
    void UpdateLight();
    void UpdateTerrain(bool force);
    float GetCarHeight() const;
    float GetCarDrawScale() const;

private:
    RendererClass* m_Renderer;          // not owned
    CameraClass* m_Camera;
    ModelClass* m_CarModel;
    bool m_carIsAsset;                  // true: m_CarModel belongs to the AssetManager and is drawn unscaled
    ModelClass* m_PostModel;
    ModelClass* m_RoadModel;
    ModelClass* m_GroundModel;

    Road m_Road;

    // Everything physical lives here: the car's chassis (carried by its RaycastVehicle), the fence posts, and a static
    // heightfield of the terrain around the car (re-centred as the car moves). Declared before the car and the fence so
    // it outlives them.
    Physics::PhysicsWorld m_World;
    std::shared_ptr<Physics::Transform> m_terrainTransform;
    std::shared_ptr<Physics::RigidBody> m_terrainBody;
    int m_terrainId;
    float m_terrainCenterX, m_terrainCenterZ;

    Car m_Car;
    DriftScore m_Score;
    Foliage m_Foliage;
    Fence m_Fence;

    std::vector<RenderItem> m_Items;
    std::vector<ModelClass::MeshVertex> m_RoadVertices;
    std::vector<ModelClass::MeshVertex> m_GroundVertices;

    float m_meshStart;                  // road distance where the current road / ground meshes begin
    bool m_meshBuilt;
    float m_cameraYaw;                  // radians, smoothed
    float m_cameraHeight;               // car height, smoothed (the suspension bobs the car; the camera should not)
    bool m_restartWasDown;              // R key state last frame, so one press = one restart
};
