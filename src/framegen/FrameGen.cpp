#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <mmsystem.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <algorithm>
#include <array>
#include <deque>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <thread>
#include "vs.h"
#include "Estimate.h"
#include "MotionAtPixel.h"
#include "DlssFrames.h"
#include "FrameAnalysis.h"
#include "BlitFrame.h"
#pragma comment(lib,"dcomp.lib")

using winrt::com_ptr;
using winrt::check_hresult;
using namespace winrt::Windows::Graphics::Capture;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using Clock = std::chrono::steady_clock;
constexpr DXGI_FORMAT Color = DXGI_FORMAT_B8G8R8A8_UNORM;

// Positive values select a manual multiplier. A negative value selects a target FPS.
static std::atomic<int> outputMode{0};
static int ParseOutputMode(const char* text) {
    bool target=strncmp(text,"fps ",4)==0;
    const char* number=target ? text+4 : text;
    char* end=nullptr;
    long value=strtol(number,&end,10);
    if(end==number || end[strspn(end," \r\n\t")]!=0) return 0;
    if(target && value>=1 && value<=1000) return -int(value);
    return !target && value>=2 && value<=4 ? int(value) : 0;
}
static double Seconds() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
static void Report(const char* message) { std::puts(message); std::fflush(stdout); }

static std::atomic<bool> hideBorder{false};
static DWORD trayPid=0;

static bool IsCaptureTarget(HWND window) {
    if (!window || window==GetDesktopWindow() || window==GetShellWindow()
        || !IsWindowVisible(window) || IsIconic(window)) return false;
    DWORD pid=0, cloaked=0;
    GetWindowThreadProcessId(window,&pid);
    if (!pid || pid==trayPid || pid==GetCurrentProcessId()) return false;
    if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return false;
    if (GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_NOACTIVATE) return false;
    wchar_t cls[128]{};
    GetClassNameW(window,cls,128);
    for(const auto* transient : {L"Progman",L"WorkerW",L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd",
        L"NotifyIconOverflowWindow",L"TopLevelWindowForOverflowXamlIsland",L"#32768",L"tooltips_class32",
        L"MultitaskingViewFrame",L"XamlExplorerHostIslandWindow"}) {
        if(wcscmp(cls,transient)==0) return false;
    }
    RECT rect{};
    return GetClientRect(window,&rect) && rect.right>=16 && rect.bottom>=16;
}

class BorderPreference {
    bool requested=false, allowed=false;
public:
    void Refresh(bool hide) {
        if(hide==requested) return;
        requested=hide; allowed=false;
        if(!hide) return;
        try {
            using winrt::Windows::Security::Authorization::AppCapabilityAccess::AppCapabilityAccessStatus;
            allowed=GraphicsCaptureAccess::RequestAccessAsync(GraphicsCaptureAccessKind::Borderless).get()
                == AppCapabilityAccessStatus::Allowed;
        } catch(const winrt::hresult_error&) { /* Older Windows builds may lack this API. */ }
    }
    void Apply(GraphicsCaptureSession const& session) const {
        try {
            if(auto options=session.try_as<IGraphicsCaptureSession3>()) {
                options.IsBorderRequired(!(requested && allowed));
                if(requested && allowed && !options.IsBorderRequired()) { Report("border hidden"); return; }
            }
        } catch(const winrt::hresult_error&) {}
        Report(requested ? "border unavailable" : "border shown");
    }
};

struct Window {
    HWND h{};
    ~Window() { if (h) DestroyWindow(h); }
};
struct Surface {
    com_ptr<ID3D11Texture2D> tex;
    com_ptr<ID3D11RenderTargetView> target;
    com_ptr<ID3D11ShaderResourceView> view;
};

class Session {
    HWND source;
    Window overlay;
    int w{}, h{}, gridW{}, gridH{};
    RECT bounds{};
    bool haveFrame=false, havePair=false, visible=false;
    winrt::handle arrival{CreateEventW(nullptr,FALSE,FALSE,nullptr)};
    double lastCapture=0, pairStart=0, period=1.0/30, lastReport=0;
    std::deque<double> captureTimes;
    unsigned inputs=0, generated=0, resetCount=0, lateCount=0;
    bool fullscreen=false;
    unsigned pictureRun=0, controlsOnly=0;
    Signature signature{},acceptedSignature{};
    com_ptr<ID3D11Device> gpu;
    com_ptr<ID3D11DeviceContext> ctx;
    com_ptr<IDXGISwapChain1> chain;
    com_ptr<IDCompositionDevice> comp;
    com_ptr<IDCompositionTarget> compTarget;
    com_ptr<IDCompositionVisual> visual;
    com_ptr<ID3D11RenderTargetView> screen;
    com_ptr<ID3D11VertexShader> vertex;
    com_ptr<ID3D11PixelShader> estimate, refine, copy;
    com_ptr<ID3D11Buffer> params;
    com_ptr<ID3D11SamplerState> sampler;
    // A batch displays the preceding original plus its generated phases.
    // One extra original keeps that preceding frame alive for all three batches.
    static constexpr int BatchCount=3;
    std::array<Surface,BatchCount+1> originals;
    int latest=0;
    Surface incoming,flow,thumbnail;
    std::unique_ptr<DlssFrames> dlss;
    winrt::handle presentReady;
    winrt::handle deadline{CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS)};
    bool waitForDisplay=false, displayCredit=false;
    int batchFactor=0, lastMode=0, bank=0, displayHz=0;
    double nextTarget=0, lastPresented=0;
    unsigned presented=0;

    void ReadDisplayRate() {
        MONITORINFOEXW info{};
        info.cbSize=sizeof(info);
        DEVMODEW mode{};
        mode.dmSize=sizeof(mode);
        displayHz=0;
        if(GetMonitorInfoW(MonitorFromWindow(source,MONITOR_DEFAULTTONEAREST),&info)
            && EnumDisplaySettingsW(info.szDevice,ENUM_CURRENT_SETTINGS,&mode) && mode.dmDisplayFrequency>1)
            displayHz=int(mode.dmDisplayFrequency);
    }
    struct Scheduled {
        double due;
        ID3D11ShaderResourceView* frame;
        int bank;
        bool generated;
    };
    std::array<std::array<Surface,3>,BatchCount> buffered;
    std::deque<Scheduled> schedule;
    com_ptr<ID3D11Texture2D> readback;
    Direct3D11CaptureFramePool pool{nullptr};
    GraphicsCaptureSession capture{nullptr};

    Surface MakeSurface(int width,int height,DXGI_FORMAT format,bool mips=false) {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=width; desc.Height=height; desc.Format=format;
        desc.ArraySize=1; desc.MipLevels=mips ? 3 : 1; desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if(mips) desc.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
        Surface result;
        check_hresult(gpu->CreateTexture2D(&desc,nullptr,result.tex.put()));
        check_hresult(gpu->CreateRenderTargetView(result.tex.get(),nullptr,result.target.put()));
        check_hresult(gpu->CreateShaderResourceView(result.tex.get(),nullptr,result.view.put()));
        return result;
    }
    void Draw(ID3D11RenderTargetView* out,int width,int height,ID3D11PixelShader* shader,
              ID3D11ShaderResourceView* prev,ID3D11ShaderResourceView* curr,
              ID3D11ShaderResourceView* motion=nullptr) {
        D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};
        ctx->RSSetViewports(1,&vp);
        ctx->OMSetRenderTargets(1,&out,nullptr);
        ID3D11ShaderResourceView* views[]={prev,curr,motion};
        ctx->PSSetShaderResources(0,3,views);
        ctx->PSSetShader(shader,nullptr,0);
        ctx->Draw(3,0);
        ID3D11ShaderResourceView* empty[3]{};
        ctx->PSSetShaderResources(0,3,empty);
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
    }
    void Constants(float t) {
        const float data[]={1.f/w,1.f/h,t,0};
        ctx->UpdateSubresource(params.get(),0,nullptr,data,0,0);
    }
    void CreateOutput(IDXGIDevice* dxgi) {
        overlay.h=CreateWindowExW(WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|
            WS_EX_NOREDIRECTIONBITMAP,L"RTXQuickSwitch.FG",L"RTX QuickSwitch · FG",WS_POPUP,
            0,0,w,h,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!overlay.h) winrt::throw_last_error();
        if(!SetLayeredWindowAttributes(overlay.h,0,255,LWA_ALPHA)) winrt::throw_last_error();
        com_ptr<IDXGIAdapter> adapter;
        check_hresult(dxgi->GetAdapter(adapter.put()));
        com_ptr<IDXGIFactory2> factory;
        check_hresult(adapter->GetParent(__uuidof(IDXGIFactory2),factory.put_void()));
        DXGI_SWAP_CHAIN_DESC1 sc{};
        sc.Width=w; sc.Height=h; sc.Format=Color; sc.SampleDesc.Count=1;
        sc.Flags=DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT; sc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT; sc.BufferCount=2;
        sc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; sc.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
        check_hresult(factory->CreateSwapChainForComposition(gpu.get(),&sc,nullptr,chain.put()));
        auto paced=chain.as<IDXGISwapChain2>();
        check_hresult(paced->SetMaximumFrameLatency(1));
        presentReady.attach(paced->GetFrameLatencyWaitableObject());
        if(!presentReady) winrt::throw_last_error();
        com_ptr<ID3D11Texture2D> back;
        check_hresult(chain->GetBuffer(0,__uuidof(ID3D11Texture2D),back.put_void()));
        check_hresult(gpu->CreateRenderTargetView(back.get(),nullptr,screen.put()));
        check_hresult(DCompositionCreateDevice(dxgi,__uuidof(IDCompositionDevice),comp.put_void()));
        check_hresult(comp->CreateTargetForHwnd(overlay.h,TRUE,compTarget.put()));
        check_hresult(comp->CreateVisual(visual.put()));
        check_hresult(visual->SetContent(chain.get()));
        check_hresult(compTarget->SetRoot(visual.get()));
        check_hresult(comp->Commit());
    }
    void Align() {
        RECT r{};
        if(FAILED(DwmGetWindowAttribute(source,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof(r)))) GetWindowRect(source,&r);
        RECT full{}; GetWindowRect(source,&full);
        if(full.right-full.left==w && full.bottom-full.top==h) r=full;
        if(!visible || !EqualRect(&bounds,&r)) {
            if (GetForegroundWindow()!=source) return;
            // Insert just above the captured window. Other apps' topmost windows, shell menus
            // and application popups must stay above the processed picture.
            HWND above=GetWindow(source,GW_HWNDPREV);
            if (above==overlay.h) above=GetWindow(overlay.h,GW_HWNDPREV);
            bool topmost=(GetWindowLongPtrW(source,GWL_EXSTYLE)&WS_EX_TOPMOST)!=0;
            if(topmost && !above) above=HWND_TOPMOST;
            if(!topmost && above && (GetWindowLongPtrW(above,GWL_EXSTYLE)&WS_EX_TOPMOST)) above=HWND_TOP;
            SetWindowPos(overlay.h,above ? above : HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,
                         SWP_NOACTIVATE|SWP_SHOWWINDOW);
            visible=true; bounds=r;
        }
    }
    // Ignore duplicate DWM captures. CPU reads only a 64x36 signature, never the full frame.
    PictureChange Difference() {
        Draw(thumbnail.target.get(),ThumbWidth,ThumbHeight,copy.get(),nullptr,incoming.view.get());
        ctx->CopyResource(readback.get(),thumbnail.tex.get());
        D3D11_MAPPED_SUBRESOURCE map{};
        check_hresult(ctx->Map(readback.get(),0,D3D11_MAP_READ,0,&map));
        Signature current;
        for(int y=0;y<ThumbHeight;++y)
            memcpy(current.data()+y*ThumbWidth*4,static_cast<const unsigned char*>(map.pData)+y*map.RowPitch,ThumbWidth*4);
        ctx->Unmap(readback.get(),0);
        auto change=FindChanges(signature,current);
        signature=current;
        return change;
    }
    bool IsSeekPreview(const PictureChange& change) const {
        POINT cursor{};
        RECT rect{};
        if(!GetCursorPos(&cursor) || !GetWindowRect(source,&rect)) return false;
        return change.nearSeekbar(double(cursor.x-rect.left)/w,double(cursor.y-rect.top)/h);
    }
    void Accept(ID3D11Texture2D* texture,double stamp,int mode) {
        D3D11_BOX box{0,0,0,UINT(w),UINT(h),1};
        ctx->CopySubresourceRegion(incoming.tex.get(),0,0,0,0,texture,0,&box);
        auto change=Difference();
        if(haveFrame && !change.any) return;
        double gap=stamp-lastCapture;
        if(fullscreen && pictureRun>=4 && lastMode==mode && gap>0 && gap<std::min(1.45*period,0.065)) {
            // A preview can extend into the picture. Only suppress these updates
            // ahead of the next video frame and close to the pointer on the timeline.
            if(change.edgesOnly() || (gap<period*0.80 && IsSeekPreview(change))) {
                ++controlsOnly;
                return;
            }
        }
        ctx->GenerateMips(incoming.view.get());
        bank=(bank+1)%BatchCount;
        while(!schedule.empty() && schedule.front().bank==bank) schedule.pop_front();
        auto& a=originals[latest];
        latest=(latest+1)%int(originals.size());
        auto& b=originals[latest];
        if(!b.tex) b=MakeSurface(w,h,Color,true);
        std::swap(b,incoming);
        havePair=haveFrame && gap>=0.004 && gap<0.15 && !SceneCut(acceptedSignature,signature);
        acceptedSignature=signature;
        if(lastMode!=mode) havePair=false;
        lastMode=mode;
        pictureRun=!change.edgesOnly() ? (havePair ? std::min(4u,pictureRun+1) : 1u) : 0u;
        if(!havePair) { ++resetCount; captureTimes.clear(); }
        captureTimes.push_back(stamp);
        if(captureTimes.size()>13) captureTimes.pop_front();
        // Window capture is quantised to refresh ticks. Use elapsed time over
        // several distinct source frames; a single short tick is not a rate change.
        if(captureTimes.size()>=4) period=(stamp-captureTimes.front())/(captureTimes.size()-1);
        int targetHz=mode<0 ? (displayHz ? std::min(-mode,displayHz) : -mode) : 0;
        int factor=mode;
        if(targetHz) {
            double ratio=targetHz*period;
            // Allow refresh-tick jitter around an integer conversion ratio.
            factor=std::clamp(int(std::ceil(ratio-0.06)),1,4);
            if(captureTimes.size()>=4 && batchFactor>=1 && batchFactor<=4
                && ratio>=batchFactor-1+0.13 && ratio<=batchFactor+0.10) factor=batchFactor;
        }
        bool interpolate=havePair && factor>1 && batchFactor>1;
        if(factor>1) {
            if(interpolate) {
                Constants(0);
                Draw(flow.target.get(),gridW,gridH,estimate.get(),a.view.get(),b.view.get());
                Draw(dlss->MotionTarget(),w,h,refine.get(),a.view.get(),b.view.get(),flow.view.get());
            } else {
                const float zero[4]{};
                ctx->ClearRenderTargetView(dlss->MotionTarget(),zero);
            }
            Draw(dlss->ColorTarget(),w,h,copy.get(),nullptr,b.view.get());
            dlss->Generate(factor-1,!interpolate);
        }
        batchFactor=factor;
        // Capture timestamps and steady_clock both use Windows QPC. A small
        // phase correction absorbs the one-refresh jitter of a 30 fps video
        // captured on (for example) a 165 Hz desktop.
        double now=Seconds();
        double capturedAt=(std::abs(now-stamp)<0.15) ? stamp : now;
        double predicted=pairStart+period;
        pairStart=havePair
            ? predicted+0.15*std::clamp(capturedAt-predicted,-period*.5,period*.5) : capturedAt;
        haveFrame=true; lastCapture=stamp; ++inputs;

        if (!havePair) {
            schedule.clear();
            double due=targetHz ? std::max(now,lastPresented+1.0/targetHz) : now;
            schedule.push_back({due,b.view.get(),bank,false});
            nextTarget=targetHz ? due+1.0/targetHz : 0;
            return;
        }

        // Allow a short lead time for capture and GPU evaluation. Keep the
        // tail of the previous pair alive while the next pair is generated.
        const double start=pairStart+period*0.75;
        std::array<ID3D11ShaderResourceView*,4> phases{a.view.get()};
        int phaseCount=interpolate ? factor : 1;
        for(int i=1;i<phaseCount;++i) {
            auto& saved=buffered[bank][i-1];
            if(!saved.view) saved=MakeSurface(w,h,DXGI_FORMAT_R8G8B8A8_UNORM);
            com_ptr<ID3D11Resource> interpolated;
            dlss->Output(i)->GetResource(interpolated.put());
            ctx->CopyResource(saved.tex.get(),interpolated.get());
            phases[i]=saved.view.get();
        }
        if(!targetHz) {
            for(int i=0;i<phaseCount;++i)
                schedule.push_back({start+period*i/phaseCount,phases[i],bank,i!=0});
            return;
        }
        // Place output on a continuous clock, including when target/source is fractional.
        // Don't repeat phases to simulate a rate above the x4 ceiling.
        double step=std::max(1.0/targetHz,period/4);
        if(nextTarget<start-step) nextTarget=start;
        int slots=std::max(0,int(std::ceil((start+period-nextTarget)/step)));
        int previousPhase=-1;
        for(int i=0;i<slots;++i) {
            int nearest=int(std::lround((nextTarget-start)*phaseCount/period));
            int phase=std::clamp(nearest,0,phaseCount-1);
            // Reserve a distinct phase for every remaining display slot.
            if(slots<=phaseCount)
                phase=std::clamp(nearest,previousPhase+1,phaseCount-(slots-i));
            schedule.push_back({nextTarget,phases[phase],bank,phase!=0});
            previousPhase=phase;
            nextTarget+=step;
        }
    }
public:
    Session(HWND hwnd,const BorderPreference& border) : source(hwnd) {
        auto factory=winrt::get_activation_factory<GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
        GraphicsCaptureItem item{nullptr};
        check_hresult(factory->CreateForWindow(source,winrt::guid_of<GraphicsCaptureItem>(),winrt::put_abi(item)));
        ReadDisplayRate();
        auto size=item.Size(); w=size.Width; h=size.Height;
        MONITORINFO monitor{sizeof(MONITORINFO)};
        RECT windowRect{};
        if(GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&monitor) && GetWindowRect(hwnd,&windowRect))
            fullscreen=EqualRect(&windowRect,&monitor.rcMonitor)!=FALSE;
        if(w<16 || h<16) throw winrt::hresult_error(E_INVALIDARG);
        gridW=(w+15)/16; gridH=(h+15)/16;
        check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,gpu.put(),nullptr,ctx.put()));
        auto dxgi=gpu.as<IDXGIDevice>();
        com_ptr<::IInspectable> inspect;
        check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(),inspect.put()));
        auto device=inspect.as<IDirect3DDevice>();
        CreateOutput(dxgi.get());
        check_hresult(gpu->CreateVertexShader(vs,sizeof(vs),nullptr,vertex.put()));
        check_hresult(gpu->CreatePixelShader(Estimate,sizeof(Estimate),nullptr,estimate.put()));
        check_hresult(gpu->CreatePixelShader(MotionAtPixel,sizeof(MotionAtPixel),nullptr,refine.put()));
        check_hresult(gpu->CreatePixelShader(BlitFrame,sizeof(BlitFrame),nullptr,copy.put()));
        ctx->VSSetShader(vertex.get(),nullptr,0);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D11_SAMPLER_DESC sd{};
        sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD=3; sd.ComparisonFunc=D3D11_COMPARISON_NEVER;
        check_hresult(gpu->CreateSamplerState(&sd,sampler.put()));
        auto s=sampler.get(); ctx->PSSetSamplers(0,1,&s);
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth=16; bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        check_hresult(gpu->CreateBuffer(&bd,nullptr,params.put()));
        auto cb=params.get(); ctx->PSSetConstantBuffers(0,1,&cb);
        incoming=MakeSurface(w,h,Color,true);
        flow=MakeSurface(gridW,gridH,DXGI_FORMAT_R16G16_FLOAT);
        thumbnail=MakeSurface(ThumbWidth,ThumbHeight,Color);
        D3D11_TEXTURE2D_DESC rd{}; thumbnail.tex->GetDesc(&rd);
        rd.Usage=D3D11_USAGE_STAGING; rd.CPUAccessFlags=D3D11_CPU_ACCESS_READ; rd.BindFlags=0;
        check_hresult(gpu->CreateTexture2D(&rd,nullptr,readback.put()));
        com_ptr<IDXGIAdapter> adapter;
        check_hresult(dxgi->GetAdapter(adapter.put()));
        dlss=std::make_unique<DlssFrames>(w,h);
        dlss->Open(adapter.get(),gpu.get(),ctx.get());
        pool=Direct3D11CaptureFramePool::CreateFreeThreaded(device,DirectXPixelFormat::B8G8R8A8UIntNormalized,2,size);
        if(!arrival) winrt::throw_last_error();
        // Keep a duplicate handle in the callback so a late dispatch cannot
        // signal a handle already released by a closing capture session.
        HANDLE dup{};
        if(!DuplicateHandle(GetCurrentProcess(),arrival.get(),GetCurrentProcess(),&dup,0,FALSE,DUPLICATE_SAME_ACCESS))
            winrt::throw_last_error();
        auto event=std::make_shared<winrt::handle>(dup);
        pool.FrameArrived([event](auto const&,auto const&) { SetEvent(event->get()); });
        capture=pool.CreateCaptureSession(item);
        if(auto opts=capture.try_as<IGraphicsCaptureSession2>()) opts.IsCursorCaptureEnabled(false);
        border.Apply(capture);
        capture.StartCapture();
        lastReport=Seconds(); std::printf("capture %llu\n",static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(source))); std::fflush(stdout);
    }
    ~Session() {
        if(overlay.h) ShowWindow(overlay.h,SW_HIDE);
        try { if(capture) capture.Close(); if(pool) pool.Close(); } catch(...) {}
    }
    void UpdateBorder(const BorderPreference& border) { border.Apply(capture); }
    void Wait() {
        bool waitCredit=waitForDisplay && !displayCredit;
        HANDLE signals[3]={arrival.get()};
        DWORD count=1;
        double timeout=schedule.empty() ? (visible ? .020 : .060) : std::clamp(schedule.front().due-Seconds(),.00005,.060);
        if(waitCredit) { signals[count++]=presentReady.get(); timeout=.030; }
        if(deadline) {
            LARGE_INTEGER relative{}; relative.QuadPart=-std::max<LONGLONG>(1,LONGLONG(timeout*10000000.0));
            if(SetWaitableTimer(deadline.get(),&relative,0,nullptr,nullptr,FALSE)) signals[count++]=deadline.get();
        }
        DWORD event=MsgWaitForMultipleObjectsEx(count,signals,DWORD(std::ceil(timeout*1000.0))+1,
            QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(waitCredit && event==WAIT_OBJECT_0+1) displayCredit=true;
    }
    void DisplayDue() {
        double now=Seconds();
        waitForDisplay=false;
        if (!schedule.empty() && schedule.front().due<=now) {
            if(displayCredit || WaitForSingleObject(presentReady.get(),0)==WAIT_OBJECT_0) {
                displayCredit=false;
                while(schedule.size()>1 && schedule[1].due<=now) { schedule.pop_front(); ++lateCount; }
                auto next=schedule.front();
                schedule.pop_front();
                Draw(screen.get(),w,h,copy.get(),nullptr,next.frame);
                check_hresult(chain->Present(1,0));
                lastPresented=now; ++presented;
                Align();
                if(next.generated) ++generated;
            } else waitForDisplay=true;
        } else if(visible && now-pairStart>=0.18) {
            ShowWindow(overlay.h,SW_HIDE); visible=false;
        }
    }
    bool Tick(int mode) {
        DisplayDue();
        if(auto frame=pool.TryGetNextFrame()) {
            auto size=frame.ContentSize();
            if(size.Width!=w || size.Height!=h) return false;
            using Access=::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;
            com_ptr<ID3D11Texture2D> texture;
            check_hresult(frame.Surface().as<Access>()->GetInterface(__uuidof(ID3D11Texture2D),texture.put_void()));
            Accept(texture.get(),frame.SystemRelativeTime().count()*1e-7,mode);
        }
        DisplayDue();
        double now=Seconds();
        if(now-lastReport>=2) {
            std::printf("frames %u %u\n",inputs,generated); std::fflush(stdout);
            if(mode<0) {
                std::printf("output %.1f\n",presented/(now-lastReport)); std::fflush(stdout);
                ReadDisplayRate();
            }
            presented=0;
            if(GetEnvironmentVariableW(L"RTXQS_TIMING",nullptr,0)) {
                std::printf("timing period_ms=%.2f resets=%u expired=%u sample_lag_ms=%.2f controls_only=%u\n",
                    period*1000,resetCount,lateCount,(now-lastCapture)*1000,controlsOnly); std::fflush(stdout);
            }
            inputs=generated=resetCount=lateCount=controlsOnly=0; lastReport=now;
        }
        return true;
    }
};

int main(int argc,char** argv) {
    if(argc==3 && strcmp(argv[1],"fps")==0) outputMode=ParseOutputMode((std::string("fps ")+argv[2]).c_str());
    else if(argc==2) outputMode=ParseOutputMode(argv[1]);
    if(!outputMode) return 2;
    try {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        if(!GraphicsCaptureSession::IsSupported()) { Report("error capture unsupported"); return 1; }
        WNDCLASSW cls{}; cls.hInstance=GetModuleHandleW(nullptr); cls.lpfnWndProc=DefWindowProcW;
        cls.lpszClassName=L"RTXQuickSwitch.FG";
        if(!RegisterClassW(&cls)) winrt::throw_last_error();
        // The tray owns stdin. Closing it also stops capture if the parent crashes.
        wchar_t value[24]{};
        if(GetEnvironmentVariableW(L"RTXQS_TRAY_PID",value,24)) trayPid=wcstoul(value,nullptr,10);
        if(GetEnvironmentVariableW(L"RTXQS_HIDE_BORDER",value,24)) hideBorder=(wcscmp(value,L"1")==0);
        std::thread([] {
            char line[32];
            while(std::fgets(line,sizeof(line),stdin)) {
                if(strncmp(line,"border ",7)==0) { hideBorder=(line[7]=='1'); continue; }
                int mode=ParseOutputMode(line);
                if(!mode) break;
                outputMode=mode;
            }
            outputMode=0;
        }).detach();
        std::unique_ptr<Session> session;
        HWND target=nullptr; bool eligible=false, appliedHide=false;
        BorderPreference border;
        double eligibleSince=0;
        Report("waiting");
        while(int mode=outputMode.load()) {
            MSG msg;
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            bool hide=hideBorder.load();
            if(hide!=appliedHide) {
                border.Refresh(hide); appliedHide=hide;
                if(session) session->UpdateBorder(border);
            }
            HWND foreground=GetForegroundWindow();
            if(target!=foreground) {
                if(session) { session.reset(); timeEndPeriod(1); }
                Report("waiting");
                target=foreground; eligible=IsCaptureTarget(target); eligibleSince=Seconds();
            }
            if(!eligible || !target) { Sleep(90); continue; }
            if(Seconds()-eligibleSince<0.12) { Sleep(20); continue; }
            try {
                if(!session) { session=std::make_unique<Session>(target,border); timeBeginPeriod(1); }
                if(!session->Tick(mode)) { session.reset(); timeEndPeriod(1); Sleep(80); }
                else session->Wait();
            } catch(const winrt::hresult_error& ex) {
                if(IsWindow(target) && GetForegroundWindow()==target) {
                    if(ex.code()!=E_ACCESSDENIED && ex.code()!=E_INVALIDARG && ex.code()!=RO_E_CLOSED
                        && ex.code()!=DXGI_ERROR_ACCESS_LOST && ex.code()!=HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED)
                        && ex.code()!=HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE)) throw;
                    if(session) { session.reset(); timeEndPeriod(1); }
                    eligible=false; Report("unavailable"); continue;
                }
                if(session) { session.reset(); timeEndPeriod(1); }
                target=nullptr; eligible=false; Report("waiting");
            }
        }
        if(session) { session.reset(); timeEndPeriod(1); }
    } catch(const winrt::hresult_error& ex) {
        std::printf("error 0x%08X\n",unsigned(ex.code())); std::fflush(stdout); return 1;
    } catch(const std::exception& ex) { std::printf("error %s\n",ex.what()); std::fflush(stdout); return 1; }
    catch(...) { Report("error frame generation"); return 1; }
    return 0;
}
