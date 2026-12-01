#ifndef XH_DEBUG_DAP_HPP
#define XH_DEBUG_DAP_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace xh::debug
{
struct HidEntry
{
    unsigned short vid = 0;
    unsigned short pid = 0;
    std::string product;
    std::string path;
};

/**
 * @brief CMSIS-DAP 探针：优先 v2（WinUSB bulk，快），否则 v1（HID，兼容）。
 *
 * 目标：绕过 GDB，用 SWD 的 AHB-AP 直接读内存，内核运行时也能取值。
 * 目前实现 SWD 单 AP（Cortex-M AHB-AP，AP0）。
 */
class DapProbe
{
 public:
    DapProbe() = default;
    ~DapProbe();

    DapProbe(const DapProbe&) = delete;
    DapProbe& operator=(const DapProbe&) = delete;

    /// 打开探针：先试 v2，再退回 v1
    bool Open(std::string* error, uint16_t vid = 0, uint16_t pid = 0);
    void Close();
    bool opened() const { return handle_ != nullptr; }

    /// 当前传输：hid / winusb
    std::string transport() const { return transport_; }

    /// 列出所有 HID（调试/诊断用）
    static std::vector<HidEntry> ListHid();

    std::string vendor();
    std::string product();

    /// 连接 SWD 目标（DAP_Connect + 线序复位 + JTAG->SWD），返回 IDCODE
    bool ConnectSwd(uint32_t* idcode, std::string* error);

    /// 传输出错后重建链路（关闭重开 + 重新 SWD 初始化）
    bool Reinit(std::string* error);

    /// 通过 AHB-AP 读内存（自动增地址）
    bool ReadMem(uint32_t addr, uint32_t len, std::vector<uint8_t>* out, std::string* error);

    /// 通过 AHB-AP 写 32 位
    bool WriteMem(uint32_t addr, uint32_t value, std::string* error);

    /// 若内核处于 halt，写入 DHCSR 让它继续跑
    bool ResumeIfHalted(std::string* error);

 private:
    bool OpenV1(std::string* error, uint16_t vid, uint16_t pid);
    bool EnsureV2(std::string* error);

    bool transfer(const std::vector<uint8_t>& out, std::vector<uint8_t>* in, std::string* error);
    bool exec(const std::vector<uint8_t>& cmd, std::vector<uint8_t>* resp, std::string* error);
    bool swj_sequence(uint32_t clock_count, const std::vector<uint8_t>& data);
    bool write_reg(uint8_t apndp, uint8_t addr2, uint32_t value);
    bool read_reg(uint8_t apndp, uint8_t addr2, uint32_t* value, std::string* error);
    bool select_ap(uint32_t apsel);
    bool ensure_connected(std::string* error);

    void* handle_ = nullptr;  // hid_device* 或 WinUSB 句柄
    std::string transport_;
    bool connected_ = false;
    uint32_t idcode_ = 0;
    std::string vendor_, product_;
};
}  // namespace xh::debug

#endif
