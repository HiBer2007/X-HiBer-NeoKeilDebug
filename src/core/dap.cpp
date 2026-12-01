#include "dap.hpp"

#include <cstring>

#ifdef _WIN32
#include <windows.h>

#include "hidapi.h"

namespace xh::debug
{
namespace
{
constexpr uint8_t kDapInfo = 0x00;
constexpr uint8_t kDapConnect = 0x02;
constexpr uint8_t kDapTransferConfigure = 0x04;
constexpr uint8_t kDapTransfer = 0x05;
constexpr uint8_t kDapTransferBlock = 0x06;
constexpr uint8_t kDapSwjClock = 0x11;
constexpr uint8_t kDapSwjSequence = 0x12;

constexpr uint8_t kDapOk = 0x01;
constexpr uint8_t kAckOk = 0x01;

std::string w2u(const wchar_t* w)
{
    if (w == nullptr) return "";
    char buf[1024] = {0};
    WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof(buf) - 1, nullptr, nullptr);
    return buf;
}

std::string lower(std::string s)
{
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
}  // namespace

DapProbe::~DapProbe() { Close(); }

void DapProbe::Close()
{
    if (handle_ != nullptr)
    {
        hid_close(static_cast<hid_device*>(handle_));
        handle_ = nullptr;
    }
    connected_ = false;
    idcode_ = 0;
}

std::string DapProbe::vendor() { return vendor_; }
std::string DapProbe::product() { return product_; }

bool DapProbe::Open(std::string* error, uint16_t vid, uint16_t pid)
{
    Close();
    std::string err;
    if (!EnsureV2(&err))
    {
        /* v2 不可用则退回 v1（HID） */
        if (!OpenV1(error != nullptr ? error : &err, vid, pid)) return false;
    }
    return true;
}

std::vector<HidEntry> DapProbe::ListHid()
{
    std::vector<HidEntry> out;
    if (hid_init() != 0) return out;
    struct hid_device_info* list = hid_enumerate(0, 0);
    for (struct hid_device_info* it = list; it != nullptr; it = it->next)
    {
        HidEntry e;
        e.vid = it->vendor_id;
        e.pid = it->product_id;
        e.product = w2u(it->product_string);
        e.path = it->path != nullptr ? it->path : "";
        out.push_back(e);
    }
    if (list != nullptr) hid_free_enumeration(list);
    return out;
}

bool DapProbe::OpenV1(std::string* error, uint16_t vid, uint16_t pid)
{
    if (hid_init() != 0)
    {
        if (error != nullptr) *error = "hidapi 初始化失败";
        return false;
    }
    struct hid_device_info* list = hid_enumerate(vid, pid);
    bool found = false;
    /* 两轮：先按产品名精确匹配；产品名读不到时退回 vendor usage page 0xFF00 / usage 0x0001 */
    for (int pass = 0; pass < 2 && !found; ++pass)
    for (struct hid_device_info* it = list; it != nullptr; it = it->next)
    {
        const std::string prod = w2u(it->product_string);
        const std::string low = lower(prod);
        const bool looks_dap = low.find("dap") != std::string::npos ||
                               low.find("cmsis") != std::string::npos ||
                               low.find("atk") != std::string::npos;
        const bool explicit_match = (vid != 0 && pid != 0);
        const bool vendor_usage = (it->usage_page == 0xFF00 && it->usage == 0x0001);
        if (pass == 0)
        {
            if (!looks_dap && !explicit_match) continue;
        }
        else if (!vendor_usage)
        {
            continue;
        }
        hid_device* dev = hid_open_path(it->path);
        if (dev == nullptr) continue;
        handle_ = dev;
        vendor_ = "";
        product_ = prod;
        transport_ = "hid";
        found = true;
        break;
    }
    if (list != nullptr) hid_free_enumeration(list);
    if (!found)
    {
        if (error != nullptr) *error = "未找到 CMSIS-DAP（HID / WinUSB 都没有）";
        return false;
    }
    return true;
}

bool DapProbe::EnsureV2(std::string* error)
{
    /* 可选：CMSIS-DAP v2（WinUSB bulk）。本机这颗 ATK-HS-V3 只有 HID 接口，
     * 这里先做探测；找到 v2 设备再切到 bulk 传输。 */
    (void)error;
    return false;
}

bool DapProbe::transfer(const std::vector<uint8_t>& out, std::vector<uint8_t>* in,
                        std::string* error)
{
    if (handle_ == nullptr || transport_ != "hid")
    {
        if (error != nullptr) *error = "DAP 未打开";
        return false;
    }
    hid_device* dev = static_cast<hid_device*>(handle_);

    std::vector<uint8_t> buf(65, 0);  // report id 0 + 64 payload
    const size_t n = out.size() > 64 ? 64 : out.size();
    std::memcpy(buf.data() + 1, out.data(), n);
    if (hid_write(dev, buf.data(), buf.size()) < 0)
    {
        if (error != nullptr) *error = "DAP 写入失败: " + w2u(hid_error(dev));
        return false;
    }

    /* 先排空可能残留的上一包应答，避免命令/应答错位 */
    {
        uint8_t junk[64];
        for (int k = 0; k < 8; ++k)
        {
            if (hid_read_timeout(dev, junk, sizeof(junk), 0) <= 0) break;
        }
    }

    std::vector<uint8_t> resp(64, 0);
    const int got = hid_read_timeout(dev, resp.data(), resp.size(), 800);
    if (got < 2)
    {
        if (error != nullptr) *error = "DAP 读取超时";
        return false;
    }
    if (in != nullptr) in->assign(resp.begin(), resp.begin() + got);
    return true;
}

bool DapProbe::exec(const std::vector<uint8_t>& cmd, std::vector<uint8_t>* resp,
                    std::string* error)
{
    if (!transfer(cmd, resp, error)) return false;
    if (resp == nullptr || resp->empty())
    {
        if (error != nullptr) *error = "DAP 空响应";
        return false;
    }
    return true;
}

bool DapProbe::swj_sequence(uint32_t clock_count, const std::vector<uint8_t>& data)
{
    std::vector<uint8_t> cmd;
    cmd.push_back(kDapSwjSequence);
    cmd.push_back(static_cast<uint8_t>(clock_count > 255 ? 0 : clock_count));
    if (clock_count > 255)
    {
        cmd.push_back(static_cast<uint8_t>(clock_count & 0xFF));
        cmd.push_back(static_cast<uint8_t>((clock_count >> 8) & 0xFF));
    }
    cmd.insert(cmd.end(), data.begin(), data.end());
    std::vector<uint8_t> resp;
    std::string err;
    if (!exec(cmd, &resp, &err)) return false;
    /* CMSIS-DAP 里 DAP_OK = 0x00（DAP_ERROR = 0xFF）；只有 DAP_Connect 的应答是端口号 */
    return resp.size() >= 2 && resp[1] == 0x00;
}

bool DapProbe::write_reg(uint8_t apndp, uint8_t addr2, uint32_t value)
{
    std::vector<uint8_t> cmd = {kDapTransfer, 0, 1};
    cmd.push_back(static_cast<uint8_t>((apndp ? 0x01 : 0x00) | (addr2 << 2)));
    cmd.push_back(static_cast<uint8_t>(value & 0xFF));
    cmd.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    cmd.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    cmd.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
    std::vector<uint8_t> resp;
    std::string err;
    if (!exec(cmd, &resp, &err)) return false;
    return resp.size() >= 3 && resp[0] == kDapTransfer && resp[2] == kAckOk;
}

bool DapProbe::read_reg(uint8_t apndp, uint8_t addr2, uint32_t* value, std::string* error)
{
    std::vector<uint8_t> cmd = {kDapTransfer, 0, 1};
    cmd.push_back(static_cast<uint8_t>((apndp ? 0x01 : 0x00) | 0x02 | (addr2 << 2)));
    std::vector<uint8_t> resp;
    if (!exec(cmd, &resp, error)) return false;
    if (resp.size() < 6 || resp[0] != kDapTransfer || resp[2] != kAckOk)
    {
        if (error != nullptr)
        {
            const int ack = resp.size() >= 3 ? resp[2] : -1;
            *error = "DAP transfer ack=" + std::to_string(ack);
        }
        return false;
    }
    if (value != nullptr)
    {
        *value = static_cast<uint32_t>(resp[3]) | (static_cast<uint32_t>(resp[4]) << 8) |
                 (static_cast<uint32_t>(resp[5]) << 16) | (static_cast<uint32_t>(resp[6]) << 24);
    }
    return true;
}

bool DapProbe::select_ap(uint32_t apsel) { return write_reg(0, 0x02, apsel); }

bool DapProbe::ConnectSwd(uint32_t* idcode, std::string* error)
{
    if (handle_ == nullptr)
    {
        if (error != nullptr) *error = "DAP 未打开";
        return false;
    }
    std::vector<uint8_t> resp;
    {
        std::vector<uint8_t> cmd = {kDapConnect, 0x01};  // SWD
        if (!exec(cmd, &resp, error)) return false;
        if (resp.size() < 2 || resp[1] == 0)
        {
            if (error != nullptr) *error = "DAP_Connect(SWD) 失败";
            return false;
        }
    }
    /* 0 Hz 会被固件当成非法时钟，实测必须给一个具体频率才能读到 IDCODE */
    exec({kDapSwjClock, 0x40, 0x42, 0x0F, 0x00}, &resp, nullptr);  // 1 MHz
    exec({kDapTransferConfigure, 0x00, 0x64, 0x00, 0x64, 0x00}, &resp, nullptr);

    std::vector<uint8_t> ones(8, 0xFF);
    if (!swj_sequence(64, ones) || !swj_sequence(16, {0x9E, 0xE7}) ||
        !swj_sequence(64, ones) || !swj_sequence(8, {0x00}))
    {
        if (error != nullptr) *error = "SWJ 线序复位失败";
        return false;
    }

    uint32_t id = 0;
    if (!read_reg(0, 0x00, &id, error))
    {
        if (error != nullptr && error->empty()) *error = "读 IDCODE 失败";
        return false;
    }

    /* Cortex-M：访问 AP 前必须给 DP CTRL/STAT 发上电请求，否则 AP 访问会 FAULT */
    if (!write_reg(0, 0x01, 0x50000000))
    {
        if (error != nullptr) *error = "DP CTRL/STAT 上电失败";
        return false;
    }

    /* AHB-AP 必须先配置 CSW（32 位、自增地址），否则 TAR/DRW 会 FAULT */
    if (!select_ap(0x00000000))
    {
        if (error != nullptr) *error = "选择 AHB-AP 失败";
        return false;
    }
    if (!write_reg(1, 0x00, 0x23000012))  // CSW
    {
        if (error != nullptr) *error = "写 AHB-AP CSW 失败";
        return false;
    }
    idcode_ = id;
    connected_ = true;
    if (idcode != nullptr) *idcode = id;
    return true;
}

bool DapProbe::Reinit(std::string* error)
{
    Close();
    if (!Open(error)) return false;
    uint32_t id = 0;
    return ConnectSwd(&id, error);
}

bool DapProbe::ensure_connected(std::string* error)
{
    if (connected_) return true;
    uint32_t id = 0;
    return ConnectSwd(&id, error);
}

bool DapProbe::ReadMem(uint32_t addr, uint32_t len, std::vector<uint8_t>* out,
                       std::string* error)
{
    out->clear();
    if (!ensure_connected(error)) return false;
    if (!write_reg(1, 0x01, addr))  // AP TAR
    {
        if (error != nullptr) *error = "写 TAR 失败";
        return false;
    }

    /* 这颗 ATK 固件的 DAP_TransferBlock 不返回数据，改用单字 DAP_Transfer，
     * 每包读 4 字节；DRW 读会自动递增 TAR。 */
    while (out->size() < len)
    {
        std::vector<uint8_t> cmd = {kDapTransfer, 0x00, 0x01, 0x0F};
        std::vector<uint8_t> resp;
        if (!exec(cmd, &resp, error)) return false;
        if (resp.size() < 7 || resp[0] != kDapTransfer || resp[1] != 0x01 ||
            resp[2] != kAckOk)
        {
            if (error != nullptr)
            {
                const int ack = resp.size() >= 3 ? resp[2] : -1;
                *error = "DAP 读内存失败 (ack=" + std::to_string(ack) + ")";
            }
            return false;
        }
        for (int i = 0; i < 4 && out->size() < len; ++i) out->push_back(resp[3 + i]);
    }
    return true;
}
bool DapProbe::WriteMem(uint32_t addr, uint32_t value, std::string* error)
{
    if (!ensure_connected(error)) return false;
    if (!write_reg(1, 0x01, addr))  // TAR
    {
        if (error != nullptr) *error = "写 TAR 失败";
        return false;
    }
    std::vector<uint8_t> cmd = {kDapTransfer, 0x00, 0x01, 0x0D};  // AP write DRW
    cmd.push_back(static_cast<uint8_t>(value & 0xFF));
    cmd.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    cmd.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    cmd.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
    std::vector<uint8_t> resp;
    if (!exec(cmd, &resp, error)) return false;
    if (resp.size() < 3 || resp[0] != kDapTransfer || resp[2] != kAckOk)
    {
        if (error != nullptr) *error = "DAP 写内存失败";
        return false;
    }
    return true;
}

bool DapProbe::ResumeIfHalted(std::string* error)
{
    constexpr uint32_t kDhcsr = 0xE000EDF0;
    std::vector<uint8_t> buf;
    if (!ReadMem(kDhcsr, 4, &buf, error)) return false;
    const uint32_t v = static_cast<uint32_t>(buf[0]) | (static_cast<uint32_t>(buf[1]) << 8) |
                       (static_cast<uint32_t>(buf[2]) << 16) |
                       (static_cast<uint32_t>(buf[3]) << 24);
    if ((v & 0x00000001u) == 0) return true;
    if (!WriteMem(kDhcsr, 0xA0500001u, error)) return false;
    return true;
}

}  // namespace xh::debug
#else
namespace xh::debug
{
DapProbe::~DapProbe() {}
void DapProbe::Close() {}
bool DapProbe::Open(std::string* e, uint16_t, uint16_t) { if (e) *e = "仅支持 Windows"; return false; }
bool DapProbe::OpenV1(std::string* e, uint16_t, uint16_t) { if (e) *e = "仅支持 Windows"; return false; }
bool DapProbe::EnsureV2(std::string*) { return false; }
std::vector<HidEntry> DapProbe::ListHid() { return {}; }
std::string DapProbe::vendor() { return ""; }
std::string DapProbe::product() { return ""; }
bool DapProbe::ConnectSwd(uint32_t*, std::string* e) { if (e) *e = "仅支持 Windows"; return false; }
bool DapProbe::ReadMem(uint32_t, uint32_t, std::vector<uint8_t>*, std::string* e)
{ if (e) *e = "仅支持 Windows"; return false; }
bool DapProbe::transfer(const std::vector<uint8_t>&, std::vector<uint8_t>*, std::string*) { return false; }
bool DapProbe::exec(const std::vector<uint8_t>&, std::vector<uint8_t>*, std::string*) { return false; }
bool DapProbe::swj_sequence(uint32_t, const std::vector<uint8_t>&) { return false; }
bool DapProbe::write_reg(uint8_t, uint8_t, uint32_t) { return false; }
bool DapProbe::read_reg(uint8_t, uint8_t, uint32_t*, std::string*) { return false; }
bool DapProbe::select_ap(uint32_t) { return false; }
bool DapProbe::ensure_connected(std::string*) { return false; }
bool DapProbe::WriteMem(uint32_t, uint32_t, std::string* e) { if (e) *e = "仅支持 Windows"; return false; }
bool DapProbe::ResumeIfHalted(std::string* e) { if (e) *e = "仅支持 Windows"; return false; }
bool DapProbe::Reinit(std::string* e) { if (e) *e = "仅支持 Windows"; return false; }
}  // namespace xh::debug
#endif
