#include "stlink.hpp"

#ifdef _WIN32
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <setupapi.h>
#include <winusb.h>

#include <cstring>

namespace xh::debug
{
namespace
{
constexpr uint8_t kGetVersion = 0xF1;
constexpr uint8_t kDebugCommand = 0xF2;
constexpr uint8_t kDfuCommand = 0xF3;
constexpr uint8_t kGetCurrentMode = 0xF5;

constexpr uint8_t kDfuExit = 0x07;

constexpr uint8_t kDebugGetStatus = 0x01;
constexpr uint8_t kDebugReadMem32 = 0x07;
constexpr uint8_t kDebugExit = 0x21;
constexpr uint8_t kDebugReadCoreId = 0x22;
constexpr uint8_t kDebugRunCore = 0x09;
constexpr uint8_t kDebugEnterSwd = 0xA3;

constexpr uint8_t kModeDfu = 0x01;
constexpr uint8_t kModeDebug = 0x02;
constexpr uint8_t kModeMass = 0x03;

const GUID kUsbDeviceGuid = {0xA5DCBF10,
                             0x6530,
                             0x11D2,
                             {0x90, 0x1F, 0x00, 0xC0, 0x4F, 0xB9, 0x51, 0xED}};

bool is_stlink_path(const std::wstring& path)
{
    std::wstring low = path;
    for (auto& c : low) c = static_cast<wchar_t>(towlower(c));
    if (low.find(L"vid_0483") == std::wstring::npos) return false;
    static const wchar_t* kPids[] = {L"pid_3748", L"pid_374a", L"pid_374b",
                                     L"pid_374e", L"pid_3752", L"pid_3744", L"pid_3753"};
    for (const wchar_t* pid : kPids)
    {
        if (low.find(pid) != std::wstring::npos) return true;
    }
    return false;
}

std::wstring find_stlink_path()
{
    HDEVINFO devs = SetupDiGetClassDevs(&kUsbDeviceGuid, nullptr, nullptr,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devs == INVALID_HANDLE_VALUE) return L"";
    std::wstring found;
    for (DWORD i = 0;; ++i)
    {
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(devs, nullptr, &kUsbDeviceGuid, i, &iface)) break;
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetail(devs, &iface, nullptr, 0, &needed, nullptr);
        if (needed == 0) continue;
        std::vector<uint8_t> detail(needed);
        auto* info = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA>(detail.data());
        info->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA);
        if (!SetupDiGetDeviceInterfaceDetail(devs, &iface, info, needed, nullptr, nullptr)) continue;
        if (is_stlink_path(info->DevicePath))
        {
            found = info->DevicePath;
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(devs);
    return found;
}
}  // namespace

StLinkProbe::~StLinkProbe() { Close(); }

bool StLinkProbe::Present()
{
    return !find_stlink_path().empty();
}

void StLinkProbe::Close()
{
    auto free_iface = reinterpret_cast<BOOL(WINAPI*)(void*)>(free_);
    if (winusb_ != nullptr && free_iface != nullptr) free_iface(winusb_);
    winusb_ = nullptr;
    if (handle_ != nullptr) CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
    if (dll_ != nullptr) FreeLibrary(static_cast<HMODULE>(dll_));
    dll_ = nullptr;
    init_ = free_ = query_settings_ = query_pipe_ = write_pipe_ = read_pipe_ = set_policy_ = nullptr;
    connected_ = false;
}

bool StLinkProbe::Open(std::string* error)
{
    Close();
    const std::wstring path = find_stlink_path();
    if (path.empty())
    {
        if (error != nullptr) *error = "未找到 ST-Link（VID_0483）";
        return false;
    }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE)
    {
        if (error != nullptr) *error = "打开 ST-Link 失败";
        return false;
    }
    HMODULE dll = LoadLibraryW(L"winusb.dll");
    if (dll == nullptr)
    {
        CloseHandle(h);
        if (error != nullptr) *error = "加载 winusb.dll 失败";
        return false;
    }
    auto init = reinterpret_cast<BOOL(WINAPI*)(HANDLE, void**)>(GetProcAddress(dll, "WinUsb_Initialize"));
    auto query_settings = reinterpret_cast<BOOL(WINAPI*)(void*, UCHAR, void*)>(
        GetProcAddress(dll, "WinUsb_QueryInterfaceSettings"));
    auto query_pipe = reinterpret_cast<BOOL(WINAPI*)(void*, UCHAR, UCHAR, void*)>(
        GetProcAddress(dll, "WinUsb_QueryPipe"));
    auto write_pipe = reinterpret_cast<BOOL(WINAPI*)(void*, UCHAR, PUCHAR, ULONG, PULONG, LPOVERLAPPED)>(
        GetProcAddress(dll, "WinUsb_WritePipe"));
    auto read_pipe = reinterpret_cast<BOOL(WINAPI*)(void*, UCHAR, PUCHAR, ULONG, PULONG, LPOVERLAPPED)>(
        GetProcAddress(dll, "WinUsb_ReadPipe"));
    auto set_policy = reinterpret_cast<BOOL(WINAPI*)(void*, UCHAR, ULONG, PVOID, ULONG)>(
        GetProcAddress(dll, "WinUsb_SetPipePolicy"));
    auto free_iface = reinterpret_cast<BOOL(WINAPI*)(void*)>(GetProcAddress(dll, "WinUsb_Free"));
    if (!init || !query_settings || !query_pipe || !write_pipe || !read_pipe || !free_iface)
    {
        FreeLibrary(dll);
        CloseHandle(h);
        if (error != nullptr) *error = "winusb.dll 导出函数缺失";
        return false;
    }

    void* winusb = nullptr;
    if (!init(h, &winusb) || winusb == nullptr)
    {
        FreeLibrary(dll);
        CloseHandle(h);
        if (error != nullptr) *error = "WinUsb_Initialize 失败（驱动不是 WinUSB？）";
        return false;
    }

    struct UsbIface
    {
        UCHAR bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting;
        UCHAR bNumEndpoints, bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol;
        UCHAR iInterface;
    } iface{};
    if (!query_settings(winusb, 0, &iface))
    {
        free_iface(winusb);
        FreeLibrary(dll);
        CloseHandle(h);
        if (error != nullptr) *error = "读取接口描述符失败";
        return false;
    }

    struct PipeInfo
    {
        UCHAR PipeType;
        UCHAR PipeId;
        USHORT MaximumPacketSize;
        USHORT MaximumTransferSize;
        USHORT PipeFlags;
    } pipe{};
    uint8_t in_id = 0, out_id = 0;
    for (UCHAR i = 0; i < iface.bNumEndpoints; ++i)
    {
        std::memset(&pipe, 0, sizeof(pipe));
        if (!query_pipe(winusb, 0, i, &pipe)) continue;
        if (pipe.PipeType != 2 /*UsbdPipeTypeBulk*/) continue;
        if (pipe.PipeId & 0x80) in_id = pipe.PipeId;
        else out_id = pipe.PipeId;
        if (pipe.MaximumPacketSize > 0) packet_ = pipe.MaximumPacketSize;
    }
    if (in_id == 0 || out_id == 0)
    {
        free_iface(winusb);
        FreeLibrary(dll);
        CloseHandle(h);
        if (error != nullptr) *error = "ST-Link 没有找到 bulk 端点";
        return false;
    }

    handle_ = h;
    winusb_ = winusb;
    dll_ = dll;
    init_ = reinterpret_cast<void*>(init);
    free_ = reinterpret_cast<void*>(free_iface);
    query_settings_ = reinterpret_cast<void*>(query_settings);
    query_pipe_ = reinterpret_cast<void*>(query_pipe);
    write_pipe_ = reinterpret_cast<void*>(write_pipe);
    read_pipe_ = reinterpret_cast<void*>(read_pipe);
    set_policy_ = reinterpret_cast<void*>(set_policy);
    pipe_in_ = in_id;
    pipe_out_ = out_id;
    return true;
}

bool StLinkProbe::bulk_write(const std::vector<uint8_t>& data, std::string* error)
{
    if (handle_ == nullptr || winusb_ == nullptr) return false;
    auto write_pipe = reinterpret_cast<BOOL(WINAPI*)(void*, UCHAR, PUCHAR, ULONG, PULONG, LPOVERLAPPED)>(
        write_pipe_);
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ev == nullptr) return false;
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD written = 0;
    BOOL ok = write_pipe(winusb_, pipe_out_, const_cast<PUCHAR>(data.data()),
                         static_cast<ULONG>(data.size()), &written, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING)
    {
        WaitForSingleObject(ev, 1000);
        ok = GetOverlappedResult(static_cast<HANDLE>(handle_), &ov, &written, FALSE);
    }
    CloseHandle(ev);
    if (!ok || written != data.size())
    {
        if (error != nullptr) *error = "ST-Link 写 USB 失败";
        return false;
    }
    return true;
}

bool StLinkProbe::bulk_read(std::vector<uint8_t>* data, std::string* error)
{
    if (handle_ == nullptr || winusb_ == nullptr) return false;
    auto read_pipe = reinterpret_cast<BOOL(WINAPI*)(void*, UCHAR, PUCHAR, ULONG, PULONG, LPOVERLAPPED)>(
        read_pipe_);
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ev == nullptr) return false;
    std::vector<uint8_t> buf(4096, 0);
    OVERLAPPED ov{};
    ov.hEvent = ev;
    DWORD got = 0;
    BOOL ok = read_pipe(winusb_, pipe_in_, buf.data(), static_cast<ULONG>(buf.size()), &got, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING)
    {
        if (WaitForSingleObject(ev, 2000) != WAIT_OBJECT_0)
        {
            CancelIoEx(static_cast<HANDLE>(handle_), &ov);
            CloseHandle(ev);
            if (error != nullptr) *error = "ST-Link 读 USB 超时";
            return false;
        }
        ok = GetOverlappedResult(static_cast<HANDLE>(handle_), &ov, &got, FALSE);
    }
    CloseHandle(ev);
    if (!ok || got == 0)
    {
        if (error != nullptr) *error = "ST-Link 读 USB 失败";
        return false;
    }
    buf.resize(got);
    *data = std::move(buf);
    return true;
}

bool StLinkProbe::command(uint8_t cmd, const std::vector<uint8_t>& payload,
                          std::vector<uint8_t>* resp, std::string* error)
{
    std::vector<uint8_t> frame(packet_ > 0 ? packet_ : 64, 0);
    frame[0] = kDebugCommand;
    frame[1] = cmd;
    for (size_t i = 0; i < payload.size() && i + 2 < frame.size(); ++i) frame[2 + i] = payload[i];
    if (!bulk_write(frame, error)) return false;
    std::vector<uint8_t> data;
    if (!bulk_read(&data, error)) return false;
    if (resp != nullptr) *resp = std::move(data);
    return true;
}

bool StLinkProbe::get_status(std::string* error)
{
    std::vector<uint8_t> resp;
    if (!command(kDebugGetStatus, {}, &resp, error)) return false;
    return resp.size() >= 2;
}

bool StLinkProbe::Connect(std::string* error, uint32_t* idcode)
{
    if (handle_ == nullptr) return false;

    /* 1) 版本 */
    {
        std::vector<uint8_t> frame(packet_, 0);
        frame[0] = kGetVersion;
        if (!bulk_write(frame, error)) return false;
        std::vector<uint8_t> resp;
        if (!bulk_read(&resp, error)) return false;
    }

    /* 2) 当前模式；DFU / MASS 先退出 */
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        std::vector<uint8_t> frame(packet_, 0);
        frame[0] = kGetCurrentMode;
        if (!bulk_write(frame, error)) return false;
        std::vector<uint8_t> resp;
        if (!bulk_read(&resp, error)) return false;
        if (resp.size() < 2) break;
        const uint8_t mode = resp[0];
        if (mode == kModeDebug) break;
        if (mode == kModeDfu || mode == kModeMass)
        {
            std::vector<uint8_t> dfu(packet_, 0);
            dfu[0] = kDfuCommand;
            dfu[1] = kDfuExit;
            if (!bulk_write(dfu, error)) return false;
            std::vector<uint8_t> discard;
            bulk_read(&discard, nullptr);
            Sleep(300);
            continue;
        }
        break;
    }

    /* 3) 进入 SWD */
    {
        std::vector<uint8_t> resp;
        if (!command(kDebugEnterSwd, {}, &resp, error))
        {
            return false;
        }
    }

    /* 4) 读 core id */
    {
        std::vector<uint8_t> resp;
        if (!command(kDebugReadCoreId, {}, &resp, error)) return false;
        if (resp.size() >= 4 && idcode != nullptr)
        {
            *idcode = static_cast<uint32_t>(resp[0]) | (static_cast<uint32_t>(resp[1]) << 8) |
                      (static_cast<uint32_t>(resp[2]) << 16) |
                      (static_cast<uint32_t>(resp[3]) << 24);
        }
    }
    connected_ = true;
    return true;
}

bool StLinkProbe::ResumeIfHalted(std::string* error)
{
    constexpr uint32_t kDhcsr = 0xE000EDF0;
    std::vector<uint8_t> buf;
    if (!ReadMem(kDhcsr, 4, &buf, error)) return false;
    const uint32_t v = static_cast<uint32_t>(buf[0]) | (static_cast<uint32_t>(buf[1]) << 8) |
                       (static_cast<uint32_t>(buf[2]) << 16) |
                       (static_cast<uint32_t>(buf[3]) << 24);
    if ((v & 1u) == 0) return true;
    std::vector<uint8_t> resp;
    return command(kDebugRunCore, {}, &resp, error);
}

bool StLinkProbe::ReadMem(uint32_t addr, uint32_t len, std::vector<uint8_t>* out, std::string* error)
{
    out->clear();
    if (!connected_)
    {
        if (!Connect(error)) return false;
    }
    uint32_t done = 0;
    while (done < len)
    {
        const uint32_t chunk = (len - done) > 1024 ? 1024 : (len - done);
        std::vector<uint8_t> payload;
        payload.push_back(static_cast<uint8_t>(addr & 0xFF));
        payload.push_back(static_cast<uint8_t>((addr >> 8) & 0xFF));
        payload.push_back(static_cast<uint8_t>((addr >> 16) & 0xFF));
        payload.push_back(static_cast<uint8_t>((addr >> 24) & 0xFF));
        payload.push_back(static_cast<uint8_t>(chunk & 0xFF));
        payload.push_back(static_cast<uint8_t>((chunk >> 8) & 0xFF));
        std::vector<uint8_t> resp;
        if (!command(kDebugReadMem32, payload, &resp, error)) return false;
        if (resp.size() < chunk)
        {
            std::string serr;
            get_status(&serr);
            if (error != nullptr) *error = "ST-Link 读内存返回不足";
            return false;
        }
        out->insert(out->end(), resp.begin(), resp.begin() + chunk);
        addr += chunk;
        done += chunk;
    }
    return true;
}
}  // namespace xh::debug
#else
namespace xh::debug
{
StLinkProbe::~StLinkProbe() {}
bool StLinkProbe::Present() { return false; }
void StLinkProbe::Close() {}
bool StLinkProbe::Open(std::string* e) { if (e) *e = "仅支持 Windows"; return false; }
bool StLinkProbe::Connect(std::string* e, uint32_t*) { if (e) *e = "仅支持 Windows"; return false; }
bool StLinkProbe::ResumeIfHalted(std::string* error)
{
    constexpr uint32_t kDhcsr = 0xE000EDF0;
    std::vector<uint8_t> buf;
    if (!ReadMem(kDhcsr, 4, &buf, error)) return false;
    const uint32_t v = static_cast<uint32_t>(buf[0]) | (static_cast<uint32_t>(buf[1]) << 8) |
                       (static_cast<uint32_t>(buf[2]) << 16) |
                       (static_cast<uint32_t>(buf[3]) << 24);
    if ((v & 1u) == 0) return true;
    std::vector<uint8_t> resp;
    return command(kDebugRunCore, {}, &resp, error);
}

bool StLinkProbe::ReadMem(uint32_t, uint32_t, std::vector<uint8_t>*, std::string* e)
{ if (e) *e = "仅支持 Windows"; return false; }
bool StLinkProbe::bulk_write(const std::vector<uint8_t>&, std::string*) { return false; }
bool StLinkProbe::bulk_read(std::vector<uint8_t>*, std::string*) { return false; }
bool StLinkProbe::command(uint8_t, const std::vector<uint8_t>&, std::vector<uint8_t>*, std::string*) { return false; }
bool StLinkProbe::get_status(std::string*) { return false; }
}  // namespace xh::debug
#endif
