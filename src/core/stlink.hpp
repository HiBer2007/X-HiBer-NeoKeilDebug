#ifndef XH_DEBUG_STLINK_HPP
#define XH_DEBUG_STLINK_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace xh::debug
{
/**
 * @brief ST-Link 原生 USB 协议（不经过 GDB/openocd）。
 *
 * 目的：和 DAP 模块一样，直接通过 AHB-AP 读内存，内核运行时也能取值。
 * 仅实现调试模式下的 SWD 读内存，够实时观测用。
 */
class StLinkProbe
{
 public:
    StLinkProbe() = default;
    ~StLinkProbe();

    StLinkProbe(const StLinkProbe&) = delete;
    StLinkProbe& operator=(const StLinkProbe&) = delete;

    /// 系统里是否有 ST-Link（USB VID 0x0483 + 已知 PID）
    static bool Present();

    bool Open(std::string* error);
    void Close();
    bool opened() const { return handle_ != nullptr; }

    /// 进入 SWD 调试模式并读 IDCODE
    bool Connect(std::string* error, uint32_t* idcode = nullptr);

    /// 读内存（32 位对齐；内部按 4 字节读）
    bool ReadMem(uint32_t addr, uint32_t len, std::vector<uint8_t>* out, std::string* error);

    /// 若内核 halt 则让它继续跑（读 DHCSR 判断）
    bool ResumeIfHalted(std::string* error);

    std::string version() const { return version_; }

 private:
    bool bulk_write(const std::vector<uint8_t>& data, std::string* error);
    bool bulk_read(std::vector<uint8_t>* data, std::string* error);
    bool command(uint8_t cmd, const std::vector<uint8_t>& payload, std::vector<uint8_t>* resp,
                 std::string* error);
    bool get_status(std::string* error);

    void* handle_ = nullptr;      // HANDLE
    void* winusb_ = nullptr;      // WINUSB_INTERFACE_HANDLE
    void* dll_ = nullptr;         // winusb.dll
    void* init_ = nullptr;
    void* free_ = nullptr;
    void* query_settings_ = nullptr;
    void* query_pipe_ = nullptr;
    void* write_pipe_ = nullptr;
    void* read_pipe_ = nullptr;
    void* set_policy_ = nullptr;
    uint8_t pipe_in_ = 0x81;
    uint8_t pipe_out_ = 0x01;
    unsigned packet_ = 64;
    std::string version_;
    bool connected_ = false;
};
}  // namespace xh::debug

#endif
