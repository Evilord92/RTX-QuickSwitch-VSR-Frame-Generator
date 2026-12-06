#pragma once
#include <d3d11_4.h>
#include <d3d12.h>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <shlobj.h>
#include "nvsdk_ngx_helpers_dlssg_d3d.h"
#pragma comment(lib,"d3d12.lib")
#pragma comment(lib,"shell32.lib")

// D3D11 captures/presents; NGX evaluates on a D3D12 queue on the same adapter.
// One shared timeline orders both the input writes and reuse of generated frames.
inline void CheckDlssInterop(HRESULT result, const char* operation) {
    if (FAILED(result)) {
        char message[256]; std::snprintf(message,sizeof(message),"DLSS-G %s (0x%08X)",operation,unsigned(result));
        throw std::runtime_error(message);
    }
}
#define CHECK_INTEROP(expression) CheckDlssInterop((expression), #expression)
class DlssFrames {
    using Resource = winrt::com_ptr<ID3D12Resource>;
    struct Shared {
        Resource resource;
        winrt::com_ptr<ID3D11RenderTargetView> target;
        winrt::com_ptr<ID3D11ShaderResourceView> view;
    };
    winrt::com_ptr<ID3D11Device5> d11;
    winrt::com_ptr<ID3D11DeviceContext4> c11;
    winrt::com_ptr<ID3D12Device> d12;
    winrt::com_ptr<ID3D12CommandQueue> queue;
    winrt::com_ptr<ID3D12CommandAllocator> allocator;
    winrt::com_ptr<ID3D12GraphicsCommandList> list;
    winrt::com_ptr<ID3D12Fence> fence;
    winrt::com_ptr<ID3D11Fence> fence11;
    winrt::handle complete{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    UINT64 serial=0, submitted=0;
    NVSDK_NGX_Handle* feature=nullptr;
    NVSDK_NGX_Parameter* params=nullptr;
    bool initialized=false;
    unsigned width,height;
    Shared color,depth,motion;
    std::array<Shared,3> outputs;
    static void Ngx(NVSDK_NGX_Result r,const char* action) {
        if(NVSDK_NGX_FAILED(r)) {
            char message[128]; std::snprintf(message,sizeof(message),"DLSS-G %s (0x%08X)",action,unsigned(r));
            throw std::runtime_error(message);
        }
    }
    void WaitGpu() {
        if (submitted && fence->GetCompletedValue()<submitted) {
            CHECK_INTEROP(fence->SetEventOnCompletion(submitted,complete.get()));
            if (WaitForSingleObject(complete.get(),5000)!=WAIT_OBJECT_0) throw std::runtime_error("GPU timeout");
        }
    }
    void Submit() {
        CHECK_INTEROP(list->Close());
        ID3D12CommandList* commands[]={list.get()};
        queue->ExecuteCommandLists(1,commands);
        const UINT64 next=++serial;
        CHECK_INTEROP(queue->Signal(fence.get(),next));
        submitted=next;
    }
    Shared Texture(DXGI_FORMAT fmt,bool output) {
        Shared s;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=width; desc.Height=height; desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Format=fmt; desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE | (output ? D3D11_BIND_UNORDERED_ACCESS : D3D11_BIND_RENDER_TARGET);
        desc.MiscFlags=D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
        winrt::com_ptr<ID3D11Texture2D> texture;
        CHECK_INTEROP(d11->CreateTexture2D(&desc,nullptr,texture.put()));
        HANDLE raw{};
        CHECK_INTEROP(texture.as<IDXGIResource1>()->CreateSharedHandle(nullptr,
            DXGI_SHARED_RESOURCE_READ|DXGI_SHARED_RESOURCE_WRITE,nullptr,&raw));
        winrt::handle handle{raw};
        CHECK_INTEROP(d12->OpenSharedHandle(handle.get(),IID_PPV_ARGS(s.resource.put())));
        if(output) CHECK_INTEROP(d11->CreateShaderResourceView(texture.get(),nullptr,s.view.put()));
        else CHECK_INTEROP(d11->CreateRenderTargetView(texture.get(),nullptr,s.target.put()));
        return s;
    }
    void Barrier(Shared& s,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={s.resource.get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,from,to};
        list->ResourceBarrier(1,&b);
    }
public:
    DlssFrames(unsigned w,unsigned h):width(w),height(h){}
    void Open(IDXGIAdapter* adapter,ID3D11Device* device,ID3D11DeviceContext* context) {
        CHECK_INTEROP(device->QueryInterface(IID_PPV_ARGS(d11.put())));
        CHECK_INTEROP(context->QueryInterface(IID_PPV_ARGS(c11.put())));
        CHECK_INTEROP(D3D12CreateDevice(adapter,D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(d12.put())));
        D3D12_COMMAND_QUEUE_DESC desc{};
        CHECK_INTEROP(d12->CreateCommandQueue(&desc,IID_PPV_ARGS(queue.put())));
        CHECK_INTEROP(d12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(allocator.put())));
        CHECK_INTEROP(d12->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.get(),nullptr,IID_PPV_ARGS(list.put())));
        CHECK_INTEROP(d12->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(fence.put())));
        HANDLE raw{};
        CHECK_INTEROP(d12->CreateSharedHandle(fence.get(),nullptr,GENERIC_ALL,nullptr,&raw));
        winrt::handle handle{raw};
        CHECK_INTEROP(d11->OpenSharedFence(handle.get(),IID_PPV_ARGS(fence11.put())));
        wchar_t exe[32768],local[MAX_PATH];
        if(!GetModuleFileNameW(nullptr,exe,32768)) winrt::throw_last_error();
        CHECK_INTEROP(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA,nullptr,SHGFP_TYPE_CURRENT,local));
        auto dir=std::filesystem::path(exe).parent_path();
        auto cache=std::filesystem::path(local)/L"RTXQuickSwitch"/L"NGX";
        std::filesystem::create_directories(cache);
        const wchar_t* location=dir.c_str();
        NVSDK_NGX_FeatureCommonInfo info{}; info.PathListInfo={&location,1};
        Ngx(NVSDK_NGX_D3D12_Init_with_ProjectID("b98028a7-fafb-43ab-bad4-84cc14975079",
            NVSDK_NGX_ENGINE_TYPE_CUSTOM,"1.0",cache.c_str(),d12.get(),&info),"init");
        initialized=true;
        Ngx(NVSDK_NGX_D3D12_GetCapabilityParameters(&params),"capabilities");
        int available=0;
        Ngx(params->Get(NVSDK_NGX_Parameter_FrameGeneration_Available,&available),"availability");
        if(!available) throw std::runtime_error("DLSS-G unavailable for this GPU/driver");
        constexpr auto fmt=DXGI_FORMAT_R8G8B8A8_UNORM;
        NVSDK_NGX_DLSSG_Create_Params create{width,height,fmt,width,height,false};
        Ngx(NGX_D3D12_CREATE_DLSSG(list.get(),1,1,&feature,params,&create),"create");
        Submit(); WaitGpu();
        color=Texture(fmt,false); depth=Texture(DXGI_FORMAT_R32_FLOAT,false);
        motion=Texture(DXGI_FORMAT_R16G16_FLOAT,false);
        for(auto& out:outputs) out=Texture(fmt,true);
        const float flat[]={0.5f,0,0,0}; c11->ClearRenderTargetView(depth.target.get(),flat);
    }
    ID3D11RenderTargetView* ColorTarget() const {return color.target.get();}
    ID3D11RenderTargetView* MotionTarget() const {return motion.target.get();}
    ID3D11ShaderResourceView* Output(unsigned index) const {return outputs.at(index-1).view.get();}
    void Generate(unsigned count,bool reset) {
        WaitGpu();
        CHECK_INTEROP(allocator->Reset());
        CHECK_INTEROP(list->Reset(allocator.get(),nullptr));
        CHECK_INTEROP(c11->Signal(fence11.get(),++serial)); c11->Flush();
        CHECK_INTEROP(queue->Wait(fence.get(),serial));
        auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        for(auto* input:{&color,&motion,&depth}) Barrier(*input,D3D12_RESOURCE_STATE_COMMON,read);
        NVSDK_NGX_DLSSG_Opt_Eval_Params opt{};
        for(auto* m:{opt.cameraViewToClip,opt.clipToCameraView,opt.clipToLensClip,opt.clipToPrevClip,opt.prevClipToClip})
            for(int i=0;i<4;++i) m[i][i]=1;
        opt.multiFrameCount=count; opt.mvecScale[0]=opt.mvecScale[1]=1.f;
        opt.cameraRight[0]=opt.cameraUp[1]=opt.cameraFwd[2]=1.f;
        opt.cameraNear=0.1f; opt.cameraFar=1000.f; opt.cameraFOV=1.f;
        opt.cameraAspectRatio=float(width)/height; opt.cameraMotionIncluded=true;
        opt.motionVectorsInvalidValue=-65504.f;
        opt.mvecsSubrectSize=opt.depthSubrectSize=opt.hudLessSubrectSize={width,height};
        NVSDK_NGX_D3D12_DLSSG_Eval_Params args{};
        args.pBackbuffer=color.resource.get(); args.pDepth=depth.resource.get(); args.pMVecs=motion.resource.get();
        for(unsigned i=1;i<=count;++i) {
            auto& out=outputs[i-1];
            Barrier(out,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            args.pOutputInterpFrame=out.resource.get(); opt.multiFrameIndex=i; opt.reset=reset;
            Ngx(NGX_D3D12_EVALUATE_DLSSG(list.get(),feature,params,&args,&opt),"evaluate");
            Barrier(out,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COMMON);
        }
        for(auto* input:{&color,&motion,&depth}) Barrier(*input,read,D3D12_RESOURCE_STATE_COMMON);
        Submit(); CHECK_INTEROP(c11->Wait(fence11.get(),submitted));
    }
    ~DlssFrames() {
        try { WaitGpu(); } catch(...) {}
        if(feature) NVSDK_NGX_D3D12_ReleaseFeature(feature);
        if(params) NVSDK_NGX_D3D12_DestroyParameters(params);
        if(initialized) NVSDK_NGX_D3D12_Shutdown1(d12.get());
    }
};

#undef CHECK_INTEROP
