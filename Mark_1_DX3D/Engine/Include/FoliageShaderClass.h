#ifndef _FOLIAGESHADERCLASS_H_
#define _FOLIAGESHADERCLASS_H_

#include <d3d11.h>
#include <d3dcompiler.h>
#include <directxmath.h>
#include <fstream>
#include "ModelClass.h"
#include "Foliage/FoliageSystem.h"
using namespace DirectX;
using namespace std;

// Draws many copies of a model in one call (instancing, B6), cut out by the texture's alpha (alpha-to-coverage), both
// sides, bent by the wind, faded out at the type's visibility range with a dither (B8: stays in the opaque pass).
// Instances come from a FoliageMultiMesh (packed, 28 bytes each).
// Use: SetInstances / UpdateInstances (only when they changed) -> Begin -> per type: SetModel, then Draw ranges -> End.
class FoliageShaderClass
{
private:
    struct FrameBufferType
    {
        XMMATRIX view;
        XMMATRIX projection;
        XMFLOAT3 lightPosition;
        float time;
        XMFLOAT3 cameraPosition;
        float windStrength;
        XMFLOAT2 windDirection;
        float windSpeed;
        float lodMaxWiden;
        XMFLOAT4 interactors[FoliageSystem::MAX_INTERACTORS];          // xyz = position, w = radius
        XMFLOAT4 interactorStrength[FoliageSystem::MAX_INTERACTORS / 4];
    };

    // Per foliage type: density thinning and the visibility range the shader fades over.
    struct TypeBufferType
    {
        float lodDistance;
        float lodMinKeep;
        float fadeEnabled;
        float padding;
        float visibilityBegin;
        float visibilityBeginMargin;
        float visibilityEnd;
        float visibilityEndMargin;
    };

    struct LightBufferType
    {
        XMFLOAT4 ambientColor;
        XMFLOAT4 diffuseColor;
    };

public:
    FoliageShaderClass();
    ~FoliageShaderClass();

    bool Initialize(ID3D11Device*, HWND);
    void Shutdown();

    // Uploads every instance; the buffer grows when needed.
    bool SetInstances(ID3D11Device*, ID3D11DeviceContext*, const FoliageInstancePacked* instances, int instanceCount);
    // Re-uploads only instances [first, first + count) (instances points at instance 0, as for SetInstances).
    void UpdateInstances(ID3D11DeviceContext*, const FoliageInstancePacked* instances, int first, int count);

    bool Begin(ID3D11DeviceContext*, XMMATRIX viewMatrix, XMMATRIX projectionMatrix,
               XMFLOAT3 cameraPosition, XMFLOAT3 lightPosition, XMFLOAT4 ambientColor, XMFLOAT4 diffuseColor,
               const FoliageWind& wind, const FoliageInteractor* interactors, ID3D11ShaderResourceView* shadowTexture);
    // Binds the model's mesh and texture and the type's density / visibility settings for the Draw calls that follow.
    bool SetModel(ID3D11DeviceContext*, ModelClass* model, const FoliageType& type);
    // Draws instances [firstInstance, firstInstance + instanceCount) of the uploaded ones as copies of the current model.
    void Draw(ID3D11DeviceContext*, int firstInstance, int instanceCount);
    void End(ID3D11DeviceContext*);

private:
    bool InitializeShader(ID3D11Device*, HWND, WCHAR*, WCHAR*);
    void ShutdownShader();
    void OutputShaderErrorMessage(ID3D10Blob*, HWND, WCHAR*);

private:
    ID3D11VertexShader* m_vertexShader;
    ID3D11PixelShader* m_pixelShader;
    ID3D11InputLayout* m_layout;
    ID3D11Buffer* m_frameBuffer;
    ID3D11Buffer* m_typeBuffer;
    ID3D11Buffer* m_lightBuffer;
    ID3D11Buffer* m_instanceBuffer;
    ID3D11SamplerState* m_sampleStateClamp;
    ID3D11SamplerState* m_sampleStateWrap;
    ID3D11RasterizerState* m_rasterState;       // no culling: blades are single sheets seen from both sides
    ID3D11BlendState* m_blendState;             // alpha-to-coverage

    ID3D11RasterizerState* m_previousRasterState;
    ID3D11BlendState* m_previousBlendState;
    FLOAT m_previousBlendFactor[4];
    UINT m_previousSampleMask;

    int m_instanceCapacity;
    int m_instanceCount;
    int m_modelIndexCount;
};

#endif
