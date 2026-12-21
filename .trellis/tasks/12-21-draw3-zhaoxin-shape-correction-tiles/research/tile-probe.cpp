#include <windows.h>
#include <d3d11_1.h>
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;
void check(HRESULT hr) {
    if (FAILED(hr)) { std::printf("HRESULT %08lX\n", static_cast<unsigned long>(hr)); throw std::runtime_error("D3D11"); }
}
constexpr UINT side = 256;
struct Global { float width, height, type; UINT offset; float color[4]; UINT op; float padding[3]; };
struct History { float target[4], uv[4]; UINT slices[4]; };
static_assert(sizeof(Global) == 48 && sizeof(History) == 48);
template<class T> void upload(ID3D11DeviceContext* c, ID3D11Buffer* b, const T& data) {
    D3D11_MAPPED_SUBRESOURCE map{};
    check(c->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &map));
    std::memcpy(map.pData, &data, sizeof(T));
    c->Unmap(b, 0);
}
ComPtr<ID3DBlob> compile(const std::wstring& file, const char* profile) {
    ComPtr<ID3DBlob> code, messages;
    auto hr = D3DCompileFromFile(file.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "main", profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
    if (FAILED(hr) && messages) std::puts(static_cast<const char*>(messages->GetBufferPointer()));
    check(hr); return code;
}
struct Views { ComPtr<ID3D11RenderTargetView> rtv; ComPtr<ID3D11ShaderResourceView> srv; };
ComPtr<ID3D11Texture2D> texture(ID3D11Device* d, DXGI_FORMAT format, UINT width, UINT slices, bool cpu = false) {
    ComPtr<ID3D11Texture2D> t;
    D3D11_TEXTURE2D_DESC ds{width, side, 1, slices, format, {1, 0},
        cpu ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT,
        cpu ? 0u : D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
        cpu ? D3D11_CPU_ACCESS_READ : 0u, 0};
    check(d->CreateTexture2D(&ds, nullptr, &t)); return t;
}
Views views(ID3D11Device* d, ID3D11Texture2D* t, DXGI_FORMAT format, UINT slice) {
    D3D11_RENDER_TARGET_VIEW_DESC rt{};
    rt.Format = format; rt.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY; rt.Texture2DArray = {0, slice, 1};
    D3D11_SHADER_RESOURCE_VIEW_DESC sr{};
    sr.Format = format; sr.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY; sr.Texture2DArray = {0, 1, slice, 1};
    Views result;
    check(d->CreateRenderTargetView(t, &rt, &result.rtv));
    check(d->CreateShaderResourceView(t, &sr, &result.srv)); return result;
}
struct ShapeCB {
    float screen[2]; UINT offset, pass; float color[4];
    float origin[2], dashOffset; UINT dashKind;
    float rect[4], dash[2], pad[2];
};
struct Primitive { float p0[2], p1[2], p2[2], p3[2], path[2], halfWidth, radius; UINT kind, flags; float pad[2]; };
static_assert(sizeof(ShapeCB)==80 && sizeof(Primitive)==64);
std::vector<UINT> probeShape(ID3D11Device* d, ID3D11DeviceContext* c, ID3DBlob* vsCode, ID3DBlob* psCode, bool compat) {
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps;
    check(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs));
    check(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps));
    constexpr UINT layerCount=16;
    auto add=texture(d,DXGI_FORMAT_B8G8R8A8_UNORM,side,layerCount);
    auto retain=texture(d,DXGI_FORMAT_R16_FLOAT,side,layerCount);
    auto staging=texture(d,DXGI_FORMAT_B8G8R8A8_UNORM,side,layerCount,true);
    D3D11_BUFFER_DESC cdesc{80,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
    ComPtr<ID3D11Buffer> constants;
    check(d->CreateBuffer(&cdesc,nullptr,&constants));
    D3D11_BUFFER_DESC vdesc{3200000,compat?D3D11_USAGE_DEFAULT:D3D11_USAGE_DYNAMIC,D3D11_BIND_SHADER_RESOURCE,
        compat?0u:D3D11_CPU_ACCESS_WRITE,D3D11_RESOURCE_MISC_BUFFER_STRUCTURED,16};
    ComPtr<ID3D11Buffer> buffer;
    check(d->CreateBuffer(&vdesc,nullptr,&buffer));
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.ViewDimension=D3D11_SRV_DIMENSION_BUFFER; sd.Buffer.NumElements=200000;
    ComPtr<ID3D11ShaderResourceView> vertices;
    check(d->CreateShaderResourceView(buffer.Get(),&sd,&vertices));
    ID3D11Buffer* cb=constants.Get();
    const D3D11_VIEWPORT viewport{0,0,side,side,0,1};
    c->ClearState();
    c->RSSetViewports(1,&viewport);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs.Get(),nullptr,0); c->PSSetShader(ps.Get(),nullptr,0);
    c->VSSetConstantBuffers(4,1,&cb); c->PSSetConstantBuffers(4,1,&cb);
    const float zero[4]{};
    for (UINT i=0;i<layerCount;++i) {
        const auto a=views(d,add.Get(),DXGI_FORMAT_B8G8R8A8_UNORM,i);
        const auto r=views(d,retain.Get(),DXGI_FORMAT_R16_FLOAT,i);
        c->ClearRenderTargetView(a.rtv.Get(),zero); c->ClearRenderTargetView(r.rtv.Get(),zero);
        ID3D11RenderTargetView* targets[]{a.rtv.Get(),r.rtv.Get()};
        c->OMSetRenderTargets(2,targets,nullptr);
        ShapeCB sc{};
        sc.screen[0]=sc.screen[1]=side;
        sc.origin[0]=float(i*side); sc.color[0]=1; sc.color[3]=1;
        Primitive p{};
        p.p0[0]=sc.origin[0]+50+7*i; p.p0[1]=54+8*i;
        p.p1[0]=29+(i%4); p.p2[1]=25+(i%5); p.halfWidth=2;
        if (i%2) { p.kind=3; p.p2[0]=1; p.p2[1]=0; p.p1[1]=21+i; p.radius=4; }
        else { p.kind=2; }
        if (compat) {
            const D3D11_BOX region{0,0,0,sizeof(Primitive),1,1};
            c->UpdateSubresource(buffer.Get(),0,&region,&p,0,0);
        } else upload(c,buffer.Get(),p);
        upload(c,constants.Get(),sc);
        ID3D11ShaderResourceView* sr=vertices.Get();
        c->VSSetShaderResources(0,1,&sr);
        c->Draw(6,0);
        sr=nullptr; c->VSSetShaderResources(0,1,&sr);
    }
    c->OMSetRenderTargets(0,nullptr,nullptr);
    c->CopyResource(staging.Get(),add.Get());
    std::vector<UINT> pixels;
    pixels.reserve(side*side*layerCount);
    for (UINT i=0;i<layerCount;++i) {
        D3D11_MAPPED_SUBRESOURCE map{};
        check(c->Map(staging.Get(),i,D3D11_MAP_READ,0,&map));
        for (UINT y=0;y<side;++y) {
            auto* row=reinterpret_cast<const UINT*>(static_cast<const char*>(map.pData)+y*map.RowPitch);
            pixels.insert(pixels.end(),row,row+side);
        }
        c->Unmap(staging.Get(),i);
    }
    return pixels;
}
bool run(D3D_DRIVER_TYPE kind, ID3DBlob* vsCode, ID3DBlob* psCode, ID3DBlob* shapeVs, ID3DBlob* shapePs) {
    ComPtr<ID3D11Device> d;
    ComPtr<ID3D11DeviceContext> c;
    D3D_FEATURE_LEVEL level{};
    const D3D_FEATURE_LEVEL requested[]{D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};
    auto create = [&](UINT flags) { return D3D11CreateDevice(nullptr, kind, nullptr, flags, requested, 2,
        D3D11_SDK_VERSION, d.ReleaseAndGetAddressOf(), &level, c.ReleaseAndGetAddressOf()); };
    const bool debug = SUCCEEDED(create(D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_DEBUG));
    if (!debug) check(create(D3D11_CREATE_DEVICE_BGRA_SUPPORT));
    ComPtr<IDXGIDevice> dxgi; check(d.As(&dxgi)); ComPtr<IDXGIAdapter> gpu; check(dxgi->GetAdapter(&gpu));
    DXGI_ADAPTER_DESC adapter{}; check(gpu->GetDesc(&adapter));
    D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
    check(d->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS,&options,sizeof(options)));
    std::printf("%s vendor=%04X device=%04X FL=%04X debug=%d ClearView=%d NO_OVERWRITE=%d\n",
        kind == D3D_DRIVER_TYPE_HARDWARE ? "HARDWARE" : "WARP", adapter.VendorId, adapter.DeviceId, level,
        debug, options.ClearView, options.MapNoOverwriteOnDynamicBufferSRV);
    ComPtr<ID3D11DeviceContext1> c1;
    if (options.ClearView) check(c.As(&c1));
    ComPtr<ID3D11VertexShader> vs; ComPtr<ID3D11PixelShader> ps;
    check(d->CreateVertexShader(vsCode->GetBufferPointer(),vsCode->GetBufferSize(),nullptr,&vs));
    check(d->CreatePixelShader(psCode->GetBufferPointer(),psCode->GetBufferSize(),nullptr,&ps));
    auto add = texture(d.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, side, 64);
    auto retain = texture(d.Get(), DXGI_FORMAT_R16_FLOAT, side, 64);
    const UINT slices[]{0, 62, 63, 1};
    const float colors[][4]{{1,0,0,1},{0,1,0,1},{0,0,1,1},{1,1,1,1}};
    const UINT expected[]{0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFFFFu};
    Views a[4], r[4];
    const float zero[4]{};
    for (UINT i=0;i<4;++i) {
        a[i]=views(d.Get(),add.Get(),DXGI_FORMAT_B8G8R8A8_UNORM,slices[i]);
        r[i]=views(d.Get(),retain.Get(),DXGI_FORMAT_R16_FLOAT,slices[i]);
        c->ClearRenderTargetView(a[i].rtv.Get(),colors[i]);
        c->ClearRenderTargetView(r[i].rtv.Get(),zero);
    }
    auto target=texture(d.Get(),DXGI_FORMAT_B8G8R8A8_UNORM,side*4,1);
    auto staging=texture(d.Get(),DXGI_FORMAT_B8G8R8A8_UNORM,side*4,1,true);
    ComPtr<ID3D11RenderTargetView> dst; check(d->CreateRenderTargetView(target.Get(),nullptr,&dst));
    D3D11_BUFFER_DESC cbds{48,D3D11_USAGE_DYNAMIC,D3D11_BIND_CONSTANT_BUFFER,D3D11_CPU_ACCESS_WRITE,0,0};
    ComPtr<ID3D11Buffer> g,h; check(d->CreateBuffer(&cbds,nullptr,&g)); check(d->CreateBuffer(&cbds,nullptr,&h));
    D3D11_SAMPLER_DESC sd{};
    sd.Filter=D3D11_FILTER_MIN_MAG_MIP_POINT; sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc=D3D11_COMPARISON_NEVER; sd.MaxLOD=D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler; check(d->CreateSamplerState(&sd,&sampler));
    D3D11_BLEND_DESC bd{};
    auto& b=bd.RenderTarget[0];
    b.BlendEnable=TRUE; b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;
    b.DestBlend=D3D11_BLEND_SRC1_COLOR; b.DestBlendAlpha=D3D11_BLEND_SRC1_ALPHA;
    b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD; b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D11BlendState> blend; check(d->CreateBlendState(&bd,&blend));
    const D3D11_VIEWPORT viewport{0,0,side*4,side,0,1};
    c->ClearRenderTargetView(dst.Get(),zero);
    c->RSSetViewports(1,&viewport);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vs.Get(),nullptr,0); c->PSSetShader(ps.Get(),nullptr,0);
    ID3D11SamplerState* s=sampler.Get(); c->PSSetSamplers(0,1,&s);
    ID3D11Buffer* cb=g.Get(); c->VSSetConstantBuffers(0,1,&cb); c->PSSetConstantBuffers(0,1,&cb);
    cb=h.Get(); c->VSSetConstantBuffers(2,1,&cb); c->PSSetConstantBuffers(2,1,&cb);
    ID3D11RenderTargetView* t=dst.Get();
    c->OMSetRenderTargets(1,&t,nullptr); c->OMSetBlendState(blend.Get(),nullptr,~0u);
    for (UINT i=0;i<4;++i) {
        upload(c.Get(),g.Get(),Global{side*4,side,15});
        upload(c.Get(),h.Get(),History{{float(i*side),0,float((i+1)*side),side},{0,0,1,1}});
        ID3D11ShaderResourceView* sr[]{a[i].srv.Get(),r[i].srv.Get(),nullptr,nullptr};
        c->PSSetShaderResources(10,4,sr); c->Draw(6,0);
        ID3D11ShaderResourceView* clear[4]{}; c->PSSetShaderResources(10,4,clear);
    }
    c->OMSetRenderTargets(0,nullptr,nullptr);
    auto read=[&](bool cleared) {
        c->CopyResource(staging.Get(),target.Get());
        D3D11_MAPPED_SUBRESOURCE map{}; check(c->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
        unsigned errors=0;
        for (UINT y=0;y<side;++y) {
            auto* row=reinterpret_cast<const UINT*>(static_cast<const char*>(map.pData)+y*map.RowPitch);
            for (UINT x=0;x<side*4;++x) {
                const bool erased = cleared && x>=side+13 && x<side*3-17 && y>=17 && y<241;
                errors += row[x] != (erased ? 0u : expected[x/side]);
            }
        }
        c->Unmap(staging.Get(),0); return errors;
    };
    const auto sliceErrors=read(false);
    unsigned clearErrors=0;
    if (c1) {
        const RECT rect{side+13,17,side*3-17,241};
        c1->ClearView(dst.Get(),zero,&rect,1);
        clearErrors=read(true);
    }
    std::printf("  production type 15 slice 0/62/63/1 mismatches=%u; partial clear mismatches=%u\n",sliceErrors,clearErrors);
    const auto shapeDynamic=probeShape(d.Get(),c.Get(),shapeVs,shapePs,false);
    const auto shapeCompat=probeShape(d.Get(),c.Get(),shapeVs,shapePs,true);
    unsigned shapeErrors=0, shapeInk=0;
    for (size_t i=0;i<shapeDynamic.size();++i) {
        shapeErrors += shapeDynamic[i]!=shapeCompat[i];
        shapeInk += (shapeCompat[i]&0xFF000000)!=0;
    }
    std::printf("  production shape shaders, 16 consecutive 64-byte updates: mismatches=%u nonzero-alpha-pixels=%u\n",shapeErrors,shapeInk);
    ComPtr<ID3D11InfoQueue> queue;
    if (SUCCEEDED(d.As(&queue))) {
        for (UINT64 i=0;i<queue->GetNumStoredMessages();++i) {
            SIZE_T bytes=0; check(queue->GetMessage(i,nullptr,&bytes));
            std::vector<char> memory(bytes);
            auto* msg=reinterpret_cast<D3D11_MESSAGE*>(memory.data()); check(queue->GetMessage(i,msg,&bytes));
            if (msg->Severity<=D3D11_MESSAGE_SEVERITY_WARNING) std::puts(msg->pDescription);
        }
    }
    return !sliceErrors && !clearErrors && !shapeErrors && shapeInk;
}
int wmain(int argc,wchar_t** argv) {
    try {
        if (argc!=2) return 2;
        const std::wstring base=argv[1];
        auto vs=compile(base+L"\\inkVertexShader.hlsl","vs_5_0");
        auto ps=compile(base+L"\\inkPixelShader.hlsl","ps_5_0");
        auto shapeVs=compile(base+L"\\shapeVertexShader.hlsl","vs_5_0");
        auto shapePs=compile(base+L"\\shapePixelShader.hlsl","ps_5_0");
        const bool hw=run(D3D_DRIVER_TYPE_HARDWARE,vs.Get(),ps.Get(),shapeVs.Get(),shapePs.Get());
        const bool warp=run(D3D_DRIVER_TYPE_WARP,vs.Get(),ps.Get(),shapeVs.Get(),shapePs.Get());
        return hw&&warp ? 0 : 1;
    } catch (const std::exception& e) { std::puts(e.what()); return 2; }
}
