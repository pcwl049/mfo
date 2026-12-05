#include "glass_tint.hpp"
#include "native_shell.hpp"
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <DispatcherQueue.h>
#include <windowsx.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <mokufu.h>
#include <filesystem>
#include <cstdio>
#include <string>
#include <exception>
using namespace winrt;
using namespace Windows::UI::Composition;
using namespace Windows::UI::Composition::Desktop;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
namespace host {
bool probe_mode(){return GetEnvironmentVariableW(L"MFO_PROBE_RECT",nullptr,0)!=0 || GetLastError()!=ERROR_ENVVAR_NOT_FOUND;}
static bool enclosed(window::Placement p){
 if(p.width<400||p.height<280||p.width>8192||p.height>8192||abs((long long)p.x)>100000||abs((long long)p.y)>100000)return false;
 RECT r{p.x,p.y,p.x+p.width,p.y+p.height};MONITORINFO m{sizeof(m)};
 return GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONULL),&m)&&!(m.dwFlags&MONITORINFOF_PRIMARY)&&r.left>=m.rcWork.left&&r.top>=m.rcWork.top&&r.right<=m.rcWork.right&&r.bottom<=m.rcWork.bottom;
}
bool probe_geometry(window::Placement& p){wchar_t b[96]{},tail{};auto n=GetEnvironmentVariableW(L"MFO_PROBE_RECT",b,96);return n&&n<96&&swscanf_s(b,L"%d,%d,%d,%d%c",&p.x,&p.y,&p.width,&p.height,&tail,1)==4&&enclosed(p);}
static bool diag{},dirty=true;
// USER32 runs its own pump during a native caption drag or border resize.
struct ModalFrames {
 HWND hwnd{}; bool moving{}, busy{};
 int lastShape{-1}; unsigned presented{};
 std::function<void(bool)> draw;
 std::exception_ptr error;
 static constexpr UINT_PTR timer=0x4D46;
 void stop(){if(moving){KillTimer(hwnd,timer);moving=false;}}
 ~ModalFrames(){stop();}
};
static thread_local ModalFrames* modal{};
static int client_cursor_id(int shape){ switch(shape){
 case ImGuiMouseCursor_TextInput:return 32513;
 case ImGuiMouseCursor_ResizeEW:return 32644;
 case ImGuiMouseCursor_ResizeNS:return 32645;
 case ImGuiMouseCursor_ResizeNWSE:return 32642;
 case ImGuiMouseCursor_ResizeNESW:return 32643;
 case ImGuiMouseCursor_ResizeAll:return 32646;
 case ImGuiMouseCursor_Hand:return 32649;
 case ImGuiMouseCursor_NotAllowed:return 32648;

 default:return 32512;}
}
static bool owned_target(HWND h,HWND target){return target && (target==h || IsChild(h,target));}
static int hit_test(HWND h,LPARAM l){
 RECT r{};GetWindowRect(h,&r);int x=GET_X_LPARAM(l)-r.left,y=GET_Y_LPARAM(l)-r.top,W=r.right-r.left,H=r.bottom-r.top;float d=GetDpiForWindow(h)/96.f;int b=int(7*d);if(!IsZoomed(h)){if(y<b)return x<b?HTTOPLEFT:x>=W-b?HTTOPRIGHT:HTTOP;if(y>=H-b)return x<b?HTBOTTOMLEFT:x>=W-b?HTBOTTOMRIGHT:HTBOTTOM;if(x<b)return HTLEFT;if(x>=W-b)return HTRIGHT;} if(y<44*d&&x<W-138*d)return HTCAPTION;
 return HTCLIENT;
}
struct CaptionDrag {
 bool held{}, moved{}, virtualZoom{};
 POINT press{}, grip{}, last{}; RECT start{}; UINT dpi{96};
 HWND foreground{}; RECT foregroundRect{};
};
static thread_local CaptionDrag drag;
static thread_local bool probeInput{};
static bool title_probe_safe(HWND h,RECT r){
 window::Placement p{r.left,r.top,r.right-r.left,r.bottom-r.top};
 if(!enclosed(p)||GetForegroundWindow()!=drag.foreground||drag.foreground==h)return false;
 RECT fg{},over{};if(!drag.foreground)return true;
 return GetWindowRect(drag.foreground,&fg)&&EqualRect(&fg,&drag.foregroundRect)&&!IntersectRect(&over,&fg,&r);
}
static void title_end(HWND h){
 drag.held=false;drag.moved=false;
 if(!diag && GetCapture()==h)ReleaseCapture();
}
static bool mouse_origin(){return (static_cast<ULONG_PTR>(GetMessageExtraInfo())&0xffffff00u)!=0xff515700u;}
static bool title_down(HWND h,POINT s){
 if(drag.held||hit_test(h,MAKELPARAM(s.x,s.y))!=HTCAPTION || !GetWindowRect(h,&drag.start))return false;
 if(diag){drag.foreground=GetForegroundWindow();if(drag.foreground&&!GetWindowRect(drag.foreground,&drag.foregroundRect))return false;
 if(!title_probe_safe(h,drag.start))return false;}
 else{if(GetCapture())return false;SetCapture(h);if(GetCapture()!=h)return false;}
 drag.last=drag.press=s;drag.grip={s.x-drag.start.left,s.y-drag.start.top};drag.dpi=GetDpiForWindow(h);drag.moved=false;drag.held=true;return true;
}
static void title_move(HWND h,POINT s){
 if(!drag.held)return;
 if(!diag&&GetCapture()!=h){drag.held=false;return;}
 drag.last=s;UINT dpi=GetDpiForWindow(h);
 if(!drag.moved){
 if(abs(s.x-drag.press.x)<GetSystemMetricsForDpi(SM_CXDRAG,drag.dpi)&&abs(s.y-drag.press.y)<GetSystemMetricsForDpi(SM_CYDRAG,drag.dpi))return;
 drag.moved=true;
 if(diag?drag.virtualZoom:IsZoomed(h)){
   // Preserve horizontal grab fraction when switching to the narrower restored window.
   if(diag)drag.virtualZoom=false;else ShowWindow(h,SW_RESTORE);
   RECT r{};if(!GetWindowRect(h,&r)||!drag.held)return;
   dpi=GetDpiForWindow(h);
   drag.grip={MulDiv(drag.grip.x,r.right-r.left,drag.start.right-drag.start.left),MulDiv(drag.grip.y,dpi,drag.dpi)};drag.dpi=dpi;
 }
 }
 LONG x=s.x-MulDiv(drag.grip.x,dpi,drag.dpi),y=s.y-MulDiv(drag.grip.y,dpi,drag.dpi);
 RECT r{};if(!GetWindowRect(h,&r))return;
 if(diag&&!title_probe_safe(h,{x,y,x+r.right-r.left,y+r.bottom-r.top})){title_end(h);return;}
 if(x!=r.left||y!=r.top)SetWindowPos(h,nullptr,x,y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
}
static void title_double(HWND h){if(drag.held)title_end(h);if(diag)drag.virtualZoom=!drag.virtualZoom;else ShowWindow(h,IsZoomed(h)?SW_RESTORE:SW_MAXIMIZE);}
static void set_corner(HWND h,bool maximized){DWM_WINDOW_CORNER_PREFERENCE p=maximized?DWMWCP_DONOTROUND:DWMWCP_ROUND;DwmSetWindowAttribute(h,DWMWA_WINDOW_CORNER_PREFERENCE,&p,sizeof(p));}
static bool title_control(int i,float d,float top,bool zoom){
 ImGui::PushStyleColor(ImGuiCol_NavCursor,ImVec4(0,0,0,0));
 bool click=ImGui::InvisibleButton(i==0?"##min":i==1?"##max":"##close",{46*d,top},ImGuiButtonFlags_EnableNav);
 ImGui::PopStyleColor();auto lo=ImGui::GetItemRectMin(),hi=ImGui::GetItemRectMax();
 bool hover=ImGui::IsItemHovered();
 bool focus=ImGui::IsItemFocused()&&ImGui::GetIO().NavVisible;
 auto* dl=ImGui::GetWindowDrawList();if(hover)dl->AddRectFilled(lo,hi,i==2?IM_COL32(174,37,57,255):IM_COL32(144,190,222,255));
 auto c=(i==2 || !hover)?IM_COL32_WHITE:IM_COL32(23,49,66,255);float x=(lo.x+hi.x)/2,y=(lo.y+hi.y)/2;
 auto P=[&](float a,float b){return ImVec2(x+a*d,y+b*d);};auto L=[&](float a,float b,float u,float v){dl->AddLine(P(a,b),P(u,v),c,1.65f*d);};
 if(!i)L(-6,0,6,0);else if(i==2){L(-5,-5,5,5);L(-5,5,5,-5);}else if(!zoom){L(-5,-5,5,-5);L(5,-5,5,5);L(5,5,-5,5);L(-5,5,-5,-5);}else{L(-3,-6,6,-6);L(6,-6,6,3);L(6,3,4,3);L(-3,-6,-3,-4);L(-6,-3,3,-3);L(3,-3,3,6);L(3,6,-6,6);L(-6,6,-6,-3);}
 if(focus)dl->AddLine({x-9*d,hi.y-4*d},{x+9*d,hi.y-4*d},IM_COL32(14,84,111,255),2*d);
 return click&&!diag;
}
static LRESULT CALLBACK wp(HWND h,UINT m,WPARAM w,LPARAM l){
 auto* f=modal && modal->hwnd==h?modal:nullptr;
 // Deliberately bypass USER32's modal SC_MOVE only for real mouse caption drags.
 // Shell drag-to-edge Snap previews are not issued; keyboard Snap and system moves stay native.
 if(diag&&m==WM_APP+0x51){
   POINT s{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
   UINT msg{};WPARAM param{};LPARAM pos=l;
   switch(w){case 1:msg=WM_NCLBUTTONDOWN;param=HTCAPTION;break;
   case 2:msg=WM_MOUSEMOVE;param=MK_LBUTTON;if(!ScreenToClient(h,&s))return 0;pos=MAKELPARAM(s.x,s.y);break;
   case 3:msg=WM_LBUTTONUP;break;case 4:msg=WM_CANCELMODE;break;case 5:msg=WM_CAPTURECHANGED;break;
   case 6:msg=WM_NCLBUTTONDBLCLK;param=HTCAPTION;break;case 7:msg=WM_KEYDOWN;param=VK_ESCAPE;break;}
   if(msg){probeInput=true;wp(h,msg,param,pos);probeInput=false;}
   return 8|(drag.held?1:0)|(drag.moved?2:0)|(drag.virtualZoom?4:0);
 }
 if(m==WM_NCLBUTTONDOWN&&w==HTCAPTION){
   if(diag&&!probeInput)return 0;
   if(probeInput||mouse_origin()){title_down(h,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});return 0;}
 }
 if(m==WM_NCLBUTTONDBLCLK&&w==HTCAPTION){
   if((probeInput||(!diag&&mouse_origin()))&&hit_test(h,l)==HTCAPTION)title_double(h);
   if(diag||mouse_origin())return 0;
 }
 if(drag.held){
   if(m==WM_KEYDOWN&&w==VK_ESCAPE){title_end(h);return 0;}
   if((!diag||probeInput)&&(m==WM_MOUSEMOVE||m==WM_NCMOUSEMOVE)){
     POINT s{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
     if(!diag){const DWORD packed=GetMessagePos();s={GET_X_LPARAM(packed),GET_Y_LPARAM(packed)};title_move(h,s);}else if(m!=WM_MOUSEMOVE||ClientToScreen(h,&s))title_move(h,s);
     return 0;
   }
   if(m==WM_CANCELMODE||m==WM_CAPTURECHANGED||m==WM_DESTROY||
      ((!diag||probeInput)&&(m==WM_LBUTTONUP||m==WM_NCLBUTTONUP))){
     title_end(h);if(m==WM_LBUTTONUP||m==WM_NCLBUTTONUP)return 0;
   }
 }
 // Read the real UI queue cursor for an isolated, nonactivating diagnostic instance.
 if(diag && m==WM_APP+0x50)return reinterpret_cast<LRESULT>(GetCursor());
 if(m==WM_SETCURSOR){
   HWND target=reinterpret_cast<HWND>(w),capture=GetCapture();
   int hit=static_cast<short>(LOWORD(l));
   if(owned_target(h,target) && (!capture || owned_target(h,capture)) && hit==HTCLIENT){
     auto shape=ImGui::GetCurrentContext()?ImGui::GetMouseCursor():ImGuiMouseCursor_Arrow;
     if(auto c=LoadCursorW(nullptr,MAKEINTRESOURCEW(client_cursor_id(shape)))){SetCursor(c);return TRUE;}
   }
   return DefWindowProcW(h,m,w,l);
 }
 if(m==WM_SIZE && w!=SIZE_MINIMIZED)set_corner(h,w==SIZE_MAXIMIZED);
 if(f)switch(m){
  case WM_ENTERSIZEMOVE:{
   if(!f->moving)f->moving=SetTimer(h,ModalFrames::timer,16,nullptr)!=0;
   return 0;
 }
 case WM_EXITSIZEMOVE:f->stop();return 0;
 case WM_NCDESTROY:f->stop();break;
 case WM_TIMER:
   if(w==ModalFrames::timer){
     if(f->moving && !f->busy && !f->error){
       try{f->draw(true);}catch(...){f->error=std::current_exception();f->stop();PostMessageW(h,WM_CANCELMODE,0,0);}
     }
     return 0;
   }break;
 }
 if(diag && m==WM_SYSCOMMAND && ((w&0xfff0)==SC_MOVE||(w&0xfff0)==SC_SIZE))return 0;
 if(diag && m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
 if(diag && m==WM_WINDOWPOSCHANGING){auto z=(WINDOWPOS*)l;RECT r{};if(GetWindowRect(h,&r)){window::Placement p{(z->flags&SWP_NOMOVE)?r.left:z->x,(z->flags&SWP_NOMOVE)?r.top:z->y,(z->flags&SWP_NOSIZE)?r.right-r.left:z->cx,(z->flags&SWP_NOSIZE)?r.bottom-r.top:z->cy};if(!enclosed(p)){z->flags|=SWP_NOMOVE|SWP_NOSIZE|SWP_HIDEWINDOW;z->flags&=~SWP_SHOWWINDOW;}z->flags|=SWP_NOACTIVATE;} }
 if(m==WM_NCCREATE){auto cs=reinterpret_cast<CREATESTRUCTW*>(l);SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(cs->lpCreateParams));}
 if((m==WM_WINDOWPOSCHANGED || m==WM_CLOSE) && !IsIconic(h)){
     auto* placement=reinterpret_cast<window::Placement*>(GetWindowLongPtrW(h,GWLP_USERDATA));RECT z{};
     if(placement && GetWindowRect(h,&z) && z.right>z.left && z.bottom>z.top){
         if(IsZoomed(h))placement->maximized=true;
         else {window::Placement now{z.left,z.top,z.right-z.left,z.bottom-z.top,false};if(!diag||enclosed(now))*placement=now;}
     }
 }
 if((!diag || !((m>=WM_MOUSEFIRST&&m<=WM_MOUSELAST)||(m>=WM_KEYFIRST&&m<=WM_KEYLAST))) && ImGui_ImplWin32_WndProcHandler(h,m,w,l))return 1;
 switch(m){
 case WM_SETTINGCHANGE:case WM_THEMECHANGED:case WM_DWMCOMPOSITIONCHANGED:dirty=true;break;
 case WM_CLOSE:DestroyWindow(h);return 0;
 case WM_ERASEBKGND:return 1;
 case WM_DPICHANGED:{auto r=(RECT*)l;if(!diag){LONG x=r->left,y=r->top;if(drag.held&&drag.moved){x=drag.last.x-MulDiv(drag.grip.x,LOWORD(w),drag.dpi);y=drag.last.y-MulDiv(drag.grip.y,HIWORD(w),drag.dpi);}SetWindowPos(h,nullptr,x,y,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);}return 0;}
 case WM_NCCALCSIZE:if(w)return 0;break;
 case WM_NCHITTEST:return hit_test(h,l);
 }return DefWindowProcW(h,m,w,l);
}
static bool material_ok(){BOOL c{};DWORD t=0,n=sizeof(t);HIGHCONTRASTW hc{sizeof(hc)};return SUCCEEDED(DwmIsCompositionEnabled(&c))&&c&&SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&!(hc.dwFlags&HCF_HIGHCONTRASTON)&&RegGetValueW(HKEY_CURRENT_USER,LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",L"EnableTransparency",RRF_RT_REG_DWORD,nullptr,&t,&n)==ERROR_SUCCESS&&t;}
int native_shell(window::Placement& p,window::Session& session,bool smoke,bool live,std::function<bool()> draw){
 diag=probe_mode();if(diag&&!probe_geometry(p))return 41;
 init_apartment(apartment_type::single_threaded);
 DispatcherQueueOptions q{sizeof(q),DQTYPE_THREAD_CURRENT,DQTAT_COM_STA};Windows::System::DispatcherQueueController controller{nullptr};
 check_hresult(CreateDispatcherQueueController(q,reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(put_abi(controller))));
 WNDCLASSW wc{};wc.style=CS_DBLCLKS;wc.hInstance=GetModuleHandleW(nullptr);wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));wc.lpfnWndProc=wp;wc.lpszClassName=L"MFO.NativeComposition";wc.hIcon=LoadIconW(wc.hInstance,L"GLFW_ICON");if(!RegisterClassW(&wc))throw_last_error();
 HWND h=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|(diag?WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW:0),wc.lpszClassName,L"风弦 MFO",WS_POPUP|(diag?0:WS_THICKFRAME|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_SYSMENU),p.x,p.y,p.width,p.height,nullptr,nullptr,wc.hInstance,&p);
 if(!h)throw_last_error(); struct OwnedWindow{HWND h;~OwnedWindow(){if(IsWindow(h))DestroyWindow(h);}} owned{h}; set_corner(h,IsZoomed(h)!=FALSE);
 com_ptr<ID3D11Device> dev;com_ptr<ID3D11DeviceContext> ctx;HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,dev.put(),nullptr,ctx.put());if(FAILED(hr))check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,dev.put(),nullptr,ctx.put()));
 auto dx=dev.as<IDXGIDevice>();com_ptr<IDXGIAdapter> ad;check_hresult(dx->GetAdapter(ad.put()));com_ptr<IDXGIFactory2> f;check_hresult(ad->GetParent(__uuidof(IDXGIFactory2),f.put_void()));
 DXGI_SWAP_CHAIN_DESC1 sd{};sd.Width=p.width;sd.Height=p.height;sd.Format=DXGI_FORMAT_B8G8R8A8_UNORM;sd.SampleDesc.Count=1;sd.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;sd.BufferCount=2;sd.Scaling=DXGI_SCALING_STRETCH;sd.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;sd.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
 com_ptr<IDXGISwapChain1> sw;check_hresult(f->CreateSwapChainForComposition(dev.get(),&sd,nullptr,sw.put()));
 Compositor comp;DesktopWindowTarget target{nullptr};auto di=comp.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>();check_hresult(di->CreateDesktopWindowTarget(h,TRUE,reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(put_abi(target))));
 auto root=comp.CreateContainerVisual();root.RelativeSizeAdjustment({0,0});target.Root(root);auto back=comp.CreateSpriteVisual(),front=comp.CreateSpriteVisual();back.RelativeSizeAdjustment({1,1});front.RelativeSizeAdjustment({1,1});root.Children().InsertAtBottom(back);root.Children().InsertAtTop(front);
 ICompositionSurface surface{nullptr};check_hresult(comp.as<ABI::Windows::UI::Composition::ICompositorInterop>()->CreateCompositionSurfaceForSwapChain(sw.get(),reinterpret_cast<ABI::Windows::UI::Composition::ICompositionSurface**>(put_abi(surface))));// Visual size and presented buffer size can change on different compositor frames.
 // Pin old pixels to client origin until the freshly laid out frame arrives.
 auto pixels=comp.CreateSurfaceBrush(surface);pixels.Stretch(CompositionStretch::None);
 pixels.HorizontalAlignmentRatio(0.f);pixels.VerticalAlignmentRatio(0.f);front.Brush(pixels);
 ImGui::CreateContext();struct GuiGuard{bool platform{},renderer{};~GuiGuard(){if(renderer)ImGui_ImplDX11_Shutdown();if(platform)ImGui_ImplWin32_Shutdown();ImGui::DestroyContext();}} guard;auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.ConfigFlags|=ImGuiConfigFlags_NavEnableKeyboard|ImGuiConfigFlags_NoMouseCursorChange;if(diag)io.ConfigFlags|=ImGuiConfigFlags_NoMouseCursorChange|ImGuiConfigFlags_NoMouse|ImGuiConfigFlags_NoKeyboard;wchar_t exe[MAX_PATH]{};GetModuleFileNameW(nullptr,exe,MAX_PATH);auto base=std::filesystem::path(exe).parent_path();std::string err;mokufu::load_theme((base/"themes/glacier_cyan.json").string(),&err);mokufu::apply_theme_to_imgui();
 auto font=(base/"assets/Inter-Regular.ttf").string();if(std::filesystem::exists(font))io.Fonts->AddFontFromFileTTF(font.c_str(),mokufu::theme().fontMd);else io.Fonts->AddFontDefault();ImFontConfig fc;fc.MergeMode=true;std::string cjk="C:/Windows/Fonts/msyh.ttc";if(!std::filesystem::exists(cjk))cjk=(base/"assets/LXGWWenKai-Regular.ttf").string();if(std::filesystem::exists(cjk))io.Fonts->AddFontFromFileTTF(cjk.c_str(),mokufu::theme().fontMd,&fc);
 if(!(guard.platform=ImGui_ImplWin32_Init(h))||!(guard.renderer=ImGui_ImplDX11_Init(dev.get(),ctx.get())))throw_hresult(E_FAIL);
 com_ptr<ID3D11RenderTargetView> rt;int limit=0;wchar_t limitText[16]{};if(diag&&GetEnvironmentVariableW(L"MFO_PROBE_FRAMES",limitText,16)){limit=_wtoi(limitText);if(limit<1||limit>600)return 43;}int oldW=0,oldH=0,frames=0;bool active=false,done=false;
 ModalFrames state{};state.hwnd=h;
 state.draw=[&](bool nested){
 if(done||state.busy||!IsWindow(h))return;
 struct FrameGuard{bool& busy;FrameGuard(bool& b):busy(b){busy=true;}~FrameGuard(){busy=false;}} rendering(state.busy);
 if(dirty){dirty=false;active=false;if(live&&material_ok()){BOOL on=TRUE;if(SUCCEEDED(DwmSetWindowAttribute(h,DWMWA_USE_HOSTBACKDROPBRUSH,&on,sizeof(on))))try{back.Brush(comp.CreateHostBackdropBrush());active=true;}catch(hresult_error const&){}}
 if(!active)back.Brush(nullptr); // Opaque swap-chain clear supplies the entire solid material.
 set_composition_material(active);}
 RECT r{};GetClientRect(h,&r);int W=r.right,H=r.bottom;if(!W||!H||IsIconic(h)){if(!nested)Sleep(30);return;}// Sample the latest committed client size once per frame, including modal timer ticks.
 if(W!=oldW||H!=oldH){root.Size({float(W),float(H)});if(diag){SetPropW(h,L"MFO.RootWidth",(HANDLE)(INT_PTR)int(root.Size().x));SetPropW(h,L"MFO.RootHeight",(HANDLE)(INT_PTR)int(root.Size().y));}ctx->OMSetRenderTargets(0,nullptr,nullptr);rt=nullptr;check_hresult(sw->ResizeBuffers(0,W,H,DXGI_FORMAT_UNKNOWN,0));com_ptr<ID3D11Texture2D> buf;check_hresult(sw->GetBuffer(0,__uuidof(ID3D11Texture2D),buf.put_void()));check_hresult(dev->CreateRenderTargetView(buf.get(),nullptr,rt.put()));oldW=W;oldH=H;}
 float dpi=GetDpiForWindow(h)/96.f;ImGui::GetStyle().FontScaleDpi=dpi;ImGui_ImplDX11_NewFrame();if(!diag)ImGui_ImplWin32_NewFrame();else io.DeltaTime=1.f/60.f;io.DisplaySize={float(W),float(H)};ImGui::NewFrame();ImGui::PushFont(nullptr,mokufu::theme().fontMd);if(diag){const auto v=mokufu::anim().spring_from(mokufu::channel_key(0x4d464f,0x71),0.f,1.f,io.DeltaTime);if(frames>=2 && v>0.001f)SetPropW(h,L"MFO.AnimStep",(HANDLE)(INT_PTR)(1+static_cast<int>(v*10000)));}auto* vp=ImGui::GetMainViewport();float top=44*dpi;
 ImGui::SetNextWindowPos({vp->Pos.x,vp->Pos.y+top});ImGui::SetNextWindowSize({vp->Size.x,vp->Size.y-top});ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{24,24});ImGui::Begin("##host",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoBringToFrontOnFocus|ImGuiWindowFlags_NoBackground|(mokufu::scroll::enabled()?ImGuiWindowFlags_NoScrollWithMouse:0));mokufu::scroll::apply("mokufu/host");done=draw();ImGui::End();ImGui::PopStyleVar();
 ImGui::SetNextWindowPos({vp->Pos.x+W-138*dpi,vp->Pos.y});ImGui::SetNextWindowSize({138*dpi,top});ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{0,0});ImGui::Begin("##sys",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoScrollbar);for(int i=0;i<3;++i){if(i)ImGui::SameLine();if(title_control(i,dpi,top,IsZoomed(h)!=FALSE)){if(i==0)ShowWindow(h,SW_MINIMIZE);else if(i==1)ShowWindow(h,IsZoomed(h)?SW_RESTORE:SW_MAXIMIZE);else PostMessageW(h,WM_CLOSE,0,0);}}ImGui::End();ImGui::PopStyleVar(2);
 ImGui::PopFont();if(diag && GetEnvironmentVariableW(L"MFO_PROBE_MARKER",nullptr,0)>0){auto* fg=ImGui::GetForegroundDrawList();auto xy=vp->Pos;fg->AddRectFilled({xy.x+8,xy.y+8},{xy.x+40,xy.y+40},IM_COL32(255,0,255,255));fg->AddRectFilled({xy.x+48,xy.y+8},{xy.x+64,xy.y+24},(frames/12)%2?IM_COL32(0,255,0,255):IM_COL32(255,255,0,255));}ImGui::Render();
 // Cursor intent can change one frame after WM_SETCURSOR (e.g. a stationary pointer over an editor).
 int shape=ImGui::GetMouseCursor();
 if(shape!=state.lastShape){state.lastShape=shape;
   if(!diag && !state.moving && !GetCapture() && IsWindowVisible(h)){
     POINT pt{};if(GetCursorPos(&pt)){HWND t=WindowFromPoint(pt);
       if(owned_target(h,t) && hit_test(h,MAKELPARAM(pt.x,pt.y))==HTCLIENT)
         SendMessageW(h,WM_SETCURSOR,reinterpret_cast<WPARAM>(t),MAKELPARAM(HTCLIENT,WM_MOUSEMOVE));
     }
   }
 }
 auto v=rt.get();ctx->OMSetRenderTargets(1,&v,nullptr);float a=active?.64f:1.f;float color[]{a*tint::red/255,a*tint::green/255,a*tint::blue/255,a};ctx->ClearRenderTargetView(v,color);ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());auto presented=sw->Present(nested?0:1,nested?DXGI_PRESENT_DO_NOT_WAIT:0);if(nested && presented==DXGI_ERROR_WAS_STILL_DRAWING)return;check_hresult(presented);if(diag&&nested&&presented==S_OK)SetPropW(h,L"MFO.ModalFrames",(HANDLE)(INT_PTR)++state.presented);if(diag){SetPropW(h,L"MFO.Frame",(HANDLE)(INT_PTR)(frames+1));SetPropW(h,L"MFO.PresentStatus",(HANDLE)(INT_PTR)(1+presented));if(IsWindowVisible(h)&&presented==S_OK)SetPropW(h,L"MFO.VisibleFrame",(HANDLE)(INT_PTR)(frames+1));}if(!frames){if(diag){SetPropW(h,L"MFO.NativeMaterial",(HANDLE)(INT_PTR)(active?1:2));SetPropW(h,L"MFO.NativeReady",(HANDLE)1);}else if(!smoke)session.present(h);}++frames;if((limit&&frames>=limit)||(smoke&&!diag&&frames>=4))done=true;if(diag&&!nested&&!IsWindowVisible(h))Sleep(20);
 };
 modal=&state;struct ResetModal{~ResetModal(){modal=nullptr;}} resetModal;
 while(IsWindow(h)&&!done){
   MSG msg;while(!done&&PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);if(state.error)std::rethrow_exception(state.error);}
   if(!done&&IsWindow(h))state.draw(false);
 }
 return 0;
}
}
