#include "Integration/ThumbnailCapture.h"
#include "Core/HelmetThumbnail.h"

#include <Windows.h>
#include <d3d11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <mutex>
#include <system_error>

namespace SuitProtocol::Thumbnail
{
    // The editor and its outstanding jobs share the native device. The immediate
    // context is used only by a single capture at a time.
    struct CaptureDevice
    {
        winrt::com_ptr<ID3D11Device> device;
        winrt::com_ptr<ID3D11DeviceContext> context;

        void Ensure()
        {
            if (device && SUCCEEDED(device->GetDeviceRemovedReason())) return;
            context = nullptr;
            device = nullptr;
            winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, device.put(), nullptr, context.put()));
        }
    };

    namespace
    {
        namespace WGC = winrt::Windows::Graphics::Capture;
        namespace DX = winrt::Windows::Graphics::DirectX;
        namespace fs = std::filesystem;

        // Jobs own their inputs until the callback returns, even if the menu has closed.
        // Keep the DLL loaded without joining worker threads under the loader lock.
        template <class Work>
        void Submit(Work work)
        {
            struct Job { Work work; HMODULE module{}; };
            auto job = std::make_unique<Job>(Job{std::move(work)});
            if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                    reinterpret_cast<LPCWSTR>(&Submit<Work>), &job->module))
                throw std::system_error(GetLastError(), std::system_category());
            auto* context = job.release();
            if (!TrySubmitThreadpoolCallback([](PTP_CALLBACK_INSTANCE instance, void* data) noexcept {
                    std::unique_ptr<Job> task{static_cast<Job*>(data)};
                    FreeLibraryWhenCallbackReturns(instance, task->module);
                    task->work(task->module);
                }, context, nullptr)) {
                const auto error = GetLastError();
                job.reset(context);
                FreeLibrary(job->module);
                throw std::system_error(error, std::system_category());
            }
        }

        fs::path LocateMod(HMODULE module)
        {
            // Resolve the installed plugin through the file handle. Creating new
            // paths in virtual Data would put generated files in MO2's overwrite.
            wchar_t path[2048]{};
            const auto nameLength = GetModuleFileNameW(module, path, std::size(path));
            if (!nameLength || nameLength >= std::size(path)) return {};
            auto file = CreateFileW(path, FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (file == INVALID_HANDLE_VALUE) return {};
            const auto length = GetFinalPathNameByHandleW(file,path,std::size(path),FILE_NAME_NORMALIZED);
            CloseHandle(file);
            if (!length || length >= std::size(path)) return {};
            fs::path plugins = fs::path(path).parent_path();
            const auto root = plugins.parent_path().parent_path();
            if (_wcsicmp(plugins.filename().c_str(),L"Plugins") ||
                _wcsicmp(plugins.parent_path().filename().c_str(),L"SFSE") ||
                !_wcsicmp(root.filename().c_str(),L"overwrite")) return {};
            return (root / Directory).make_preferred();
        }

        BOOL CALLBACK FindGame(HWND window, LPARAM out)
        {
            DWORD pid{};
            GetWindowThreadProcessId(window,&pid);
            if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) ||
                GetWindow(window,GW_OWNER)) return TRUE;
            wchar_t title[128]{};
            GetWindowTextW(window,title,std::size(title));
            if (!std::wstring_view(title).starts_with(L"Starfield")) return TRUE;
            *reinterpret_cast<HWND*>(out) = window;
            return FALSE;
        }

        struct Apartment
        {
            Apartment() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
            ~Apartment() { winrt::uninit_apartment(); }
        };

        struct Session
        {
            WGC::Direct3D11CaptureFramePool pool{nullptr};
            WGC::GraphicsCaptureSession capture{nullptr};
            ~Session()
            {
                try { if (capture) capture.Close(); } catch (...) {}
                try { if (pool) pool.Close(); } catch (...) {}
            }
        };

        void ReadPage(Page& page, CaptureDevice& gpu, HMODULE module)
        {
            // MO2 may not mount files written earlier in this session. Check
            // the physical cache on the worker before opening a capture session.
            const auto dir = LocateMod(module);
            if (dir.empty()) throw std::runtime_error("Missing thumbnail output directory");
            std::array<unsigned, 12> slots{};
            unsigned count{};
            for (unsigned i = 0; i < page.files.size() && !page.Cancelled(); ++i) {
                if (page.files[i].empty() || (!page.refresh && Valid(dir / page.files[i]))) continue;
                slots[count++] = i;
            }
            if (!count || page.Cancelled()) return;

            Apartment apartment;
            HWND window{};
            EnumWindows(FindGame,reinterpret_cast<LPARAM>(&window));
            if (!window || !WGC::GraphicsCaptureSession::IsSupported())
                throw std::runtime_error("Game window capture unavailable");
            auto factory = winrt::get_activation_factory<WGC::GraphicsCaptureItem,IGraphicsCaptureItemInterop>();
            WGC::GraphicsCaptureItem item{nullptr};
            winrt::check_hresult(factory->CreateForWindow(window,winrt::guid_of<WGC::GraphicsCaptureItem>(),winrt::put_abi(item)));
            const auto size = item.Size();
            RECT client{};
            if (!GetClientRect(window,&client) || size.Width != client.right || size.Height != client.bottom ||
                size.Width > 8192 || size.Height > 8192 || !Region(size.Width,size.Height,0,page.layout).side)
                throw std::runtime_error("Unrecognized game client dimensions");

            gpu.Ensure();
            auto& device = gpu.device;
            auto& context = gpu.context;
            auto dxgi = device.as<IDXGIDevice>();
            winrt::com_ptr<::IInspectable> inspectable;
            winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(),inspectable.put()));
            Session session;
            session.pool = WGC::Direct3D11CaptureFramePool::CreateFreeThreaded(
                inspectable.as<DX::Direct3D11::IDirect3DDevice>(),DX::DirectXPixelFormat::B8G8R8A8UIntNormalized,1,size);
            session.capture = session.pool.CreateCaptureSession(item);
            session.capture.IsCursorCaptureEnabled(false);
            auto ready = std::make_shared<winrt::handle>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (!*ready) winrt::throw_last_error();
            const auto arrived = session.pool.FrameArrived(winrt::auto_revoke,
                [ready](auto&&, auto&&) noexcept { SetEvent(ready->get()); });
            std::stop_callback cancel(page.cancellation.get_token(), [ready] { SetEvent(ready->get()); });
            if (page.Cancelled()) return;
            session.capture.StartCapture();
            if (WaitForSingleObject(ready->get(), 800) != WAIT_OBJECT_0)
                throw std::runtime_error("Game frame capture timed out");
            if (page.Cancelled()) return;
            auto frame = session.pool.TryGetNextFrame();
            if (!frame || frame.ContentSize().Width != size.Width || frame.ContentSize().Height != size.Height)
                throw std::runtime_error("Game frame unavailable or resized");
            auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            winrt::com_ptr<ID3D11Texture2D> source;
            winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D),source.put_void()));
            D3D11_TEXTURE2D_DESC desc{};
            source->GetDesc(&desc);
            if (desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.SampleDesc.Count != 1 ||
                desc.Width < unsigned(size.Width) || desc.Height < unsigned(size.Height))
                throw std::runtime_error("Unexpected frame format");

            // Pack only missing squares into a vertical strip. Queue every
            // GPU copy before the single blocking Map, including sparse pages.
            desc.Width = Region(size.Width,size.Height,0,page.layout).side;
            desc.Height = desc.Width * count;
            desc.ArraySize = desc.MipLevels = 1;
            desc.BindFlags = desc.MiscFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            winrt::com_ptr<ID3D11Texture2D> strip;
            winrt::check_hresult(device->CreateTexture2D(&desc,nullptr,strip.put()));
            for (unsigned row = 0; row < count; ++row) {
                if (page.Cancelled()) return;
                const auto [x,y,side] = Region(size.Width,size.Height,slots[row],page.layout);
                if (side != desc.Width || x > unsigned(size.Width)-side || y > unsigned(size.Height)-side)
                    throw std::runtime_error("Invalid thumbnail bounds");
                const D3D11_BOX box{x,y,0,x+side,y+side,1};
                context->CopySubresourceRegion(strip.get(),0,0,row*side,0,source.get(),0,&box);
            }
            std::array<std::vector<std::uint32_t>,12> images;
            D3D11_MAPPED_SUBRESOURCE read{};
            winrt::check_hresult(context->Map(strip.get(),0,D3D11_MAP_READ,0,&read));
            try {
                const auto stride = std::size_t(read.RowPitch) * desc.Width;
                const auto* pixels = static_cast<const std::uint8_t*>(read.pData);
                for (unsigned row = 0; row < count && !page.Cancelled(); ++row)
                    images[slots[row]] = Pixels({pixels + row*stride, stride}, read.RowPitch, desc.Width);
            } catch (...) { context->Unmap(strip.get(),0); throw; }
            context->Unmap(strip.get(),0);
            frame.Close();
            session.capture.Close();
            session.capture = nullptr;
            if (page.Cancelled()) return;
            std::error_code ec;
            fs::create_directories(dir,ec);
            if (ec) throw std::system_error(ec, "Creating thumbnail cache");
            for (unsigned row = 0; row < count && !page.Cancelled(); ++row) {
                const auto i = slots[row];
                if (images[i].empty()) page.error += std::format(" rejected[{}]",i);
                else if (!Save(dir/page.files[i],images[i])) page.error += std::format(" write failed[{}]",i);
                else ++page.saved;
            }
        }
    }

    std::shared_ptr<CacheCheck> CheckCache(std::string url)
    {
        auto result = std::make_shared<CacheCheck>(CacheState::Pending);
        try {
            Submit([result, url = std::move(url)](HMODULE) noexcept {
                bool hit{};
                try { hit = Valid(fs::path("Data") / url); } catch (...) {}
                result->store(hit ? CacheState::Hit : CacheState::Miss);
            });
        } catch (...) {
            result->store(CacheState::Miss);
        }
        return result;
    }

    void Capture(const std::shared_ptr<Page>& page, std::shared_ptr<CaptureDevice>& device)
    {
        if (!device) device = std::make_shared<CaptureDevice>();
        Submit([page, device](HMODULE module) noexcept {
            // A closing menu may still be writing the same file. The SRW lock
            // requires no teardown while a worker is finishing.
            static winrt::slim_mutex gate;
            static_assert(std::is_trivially_destructible_v<decltype(gate)>);
            try {
                std::scoped_lock lock(gate);
                if (!page->Cancelled()) ReadPage(*page, *device, module);
            } catch (const winrt::hresult_error& e) {
                page->unavailable = true;
                try { page->error = winrt::to_string(e.message()); } catch (...) {}
            } catch (const std::exception& e) {
                page->unavailable = true;
                try { page->error = e.what(); } catch (...) {}
            } catch (...) {
                page->unavailable = true;
            }
            page->done = true;
        });
    }
}
