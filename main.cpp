/**
 * main.cpp - 元宝 Bot GUI（全部代码：后端 + Qt QML 入口）
 *
 * 本文件是整个程序唯一的编译单元，内含：
 *   1) 跨平台兼容层与全部类型声明
 *   2) #ifdef YUANBAO_IMPLEMENTATION 包住的后端实现
 *      （元宝 / QQ / 微信 三通道、思考气泡、JSON、HTTP·TLS 等）
 *   3) Qt QML 界面入口（fatalBox / qtLogHandler / main）
 *
 * 其他源文件（QtApi.cpp / AppRuntime.cpp）也 #include 本文件，但只取声明：
 *   - CMake 只对 main.cpp 这一个翻译单元定义 YUANBAO_IMPLEMENTATION
 *   - 各 TU 都必须最先包含本文件（Windows: winsock2.h 先于 windows.h）
 */
// include guard（main.cpp 既作为主文件编译，也被 QtApi.cpp/AppRuntime.cpp include；
// 用宏而非 #pragma once，避免主文件编译时的无谓警告）
#ifndef YUANBAO_BACKEND_SINGLE_FILE
#define YUANBAO_BACKEND_SINGLE_FILE

#include <string>
#include <vector>
#include <deque>
#include <utility>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <filesystem>
#ifndef YUANBAO_NO_OPENSSL
  #include <openssl/ssl.h>
#endif

// ═══════════════════════════════════════════════
//  跨平台兼容层
// ═══════════════════════════════════════════════
#if defined(_WIN32) || defined(_WIN64)
  #define YUANBAO_PLATFORM_WINDOWS 1
  #define WIN32_LEAN_AND_MEAN
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  #include <io.h>
  #ifdef REPEAT
    #undef REPEAT
  #endif
  #ifdef DEFAULT
    #undef DEFAULT
  #endif
  #ifdef ALTERNATE
    #undef ALTERNATE
  #endif
  #ifdef RANDOM
    #undef RANDOM
  #endif
  #ifdef DELETE
    #undef DELETE
  #endif
  #ifdef GetMessage
    #undef GetMessage
  #endif
  #ifdef SendMessage
    #undef SendMessage
  #endif
  #ifdef GetObject
    #undef GetObject
  #endif
  #ifdef ERROR
    #undef ERROR
  #endif
  #ifdef RGB
    #undef RGB
  #endif
  #ifdef TRANSPARENT
    #undef TRANSPARENT
  #endif

  #ifndef ssize_t
    typedef SSIZE_T ssize_t;
  #endif

  #ifndef close_socket
    #define close_socket(s) ::closesocket(s)
  #endif
  #ifndef MSG_NOSIGNAL
    #define MSG_NOSIGNAL 0
  #endif

  #include <direct.h>
  #define mkdir(path, mode) _mkdir(path)
  #define unlink _unlink
  #define localtime_r(tp, tm) localtime_s(tm, tp)

  struct yb_dirent { char d_name[260]; };
  typedef struct { HANDLE handle; WIN32_FIND_DATAA findData; yb_dirent ent; int first; } yb_DIR;

  inline yb_DIR* yb_opendir(const char* path) {
      std::string pattern(path);
      if (!pattern.empty() && pattern.back() != '\\' && pattern.back() != '/')
          pattern += "\\*";
      else pattern += "*";
      yb_DIR* d = new yb_DIR();
      d->handle = FindFirstFileA(pattern.c_str(), &d->findData);
      if (d->handle == INVALID_HANDLE_VALUE) { delete d; return nullptr; }
      d->first = 1;
      return d;
  }
  inline yb_dirent* yb_readdir(yb_DIR* d) {
      if (!d) return nullptr;
      if (d->first) { d->first = 0; }
      else { if (!FindNextFileA(d->handle, &d->findData)) return nullptr; }
      strncpy(d->ent.d_name, d->findData.cFileName, sizeof(d->ent.d_name) - 1);
      d->ent.d_name[sizeof(d->ent.d_name) - 1] = '\0';
      return &d->ent;
  }
  inline void yb_closedir(yb_DIR* d) { if (d) { FindClose(d->handle); delete d; } }
  #define opendir yb_opendir
  #define readdir yb_readdir
  #define closedir yb_closedir
  #define dirent yb_dirent
  #define DIR yb_DIR

  #ifndef MAP_FAILED
    #define MAP_FAILED ((void*)-1)
  #endif

#elif defined(__linux__) || defined(__ANDROID__)
  #define YUANBAO_PLATFORM_LINUX 1
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  #include <fcntl.h>
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <sys/time.h>
  #include <sys/select.h>
  #include <netdb.h>
  #include <dirent.h>
  #include <errno.h>
  #define close_socket(s) ::close(s)

#elif defined(__APPLE__) || defined(__MACH__)
  #define YUANBAO_PLATFORM_MACOS 1
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <unistd.h>
  #include <fcntl.h>
  #include <sys/mman.h>
  #include <sys/stat.h>
  #include <sys/time.h>
  #include <sys/select.h>
  #include <netdb.h>
  #include <dirent.h>
  #include <errno.h>
  #define close_socket(s) ::close(s)

#else
  #error "Unsupported platform"
#endif

// ═══════════════════════════════════════════════
//  跨平台网络工具
// ═══════════════════════════════════════════════
namespace yb_platform {

inline bool net_init() {
#ifdef YUANBAO_PLATFORM_WINDOWS
    WSADATA wsaData;
    return WSAStartup(MAKEWORD(2, 2), &wsaData) == 0;
#else
    return true;
#endif
}

inline void net_cleanup() {
#ifdef YUANBAO_PLATFORM_WINDOWS
    WSACleanup();
#endif
}

inline bool set_recv_timeout(int fd, int timeout_ms) {
#ifdef YUANBAO_PLATFORM_WINDOWS
    DWORD tv = (DWORD)timeout_ms;
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv)) == 0;
#else
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0;
#endif
}

inline bool set_send_timeout(int fd, int timeout_ms) {
#ifdef YUANBAO_PLATFORM_WINDOWS
    DWORD tv = (DWORD)timeout_ms;
    return setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv)) == 0;
#else
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
#endif
}

inline uint64_t now_ms() {
#ifdef YUANBAO_PLATFORM_WINDOWS
    static LARGE_INTEGER freq = {};   // {} 值初始化全部成员（{0} 会触发 -Wmissing-field-initializers）
    if (freq.QuadPart == 0) {
        // 防御：QueryPerformanceFrequency 失败时 freq 仍为 0，直接相除会除零崩溃
        if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0)
            return (uint64_t)GetTickCount64();
    }
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return (uint64_t)(counter.QuadPart * 1000 / freq.QuadPart);
#else
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
#endif
}

} // namespace yb_platform

#ifdef YUANBAO_PLATFORM_WINDOWS
  #define YB_SEND(fd, buf, len, flags) ::send(fd, (const char*)(buf), (int)(len), flags)
  #define YB_RECV(fd, buf, len, flags) ::recv(fd, (char*)(buf), (int)(len), flags)
#else
  #define YB_SEND(fd, buf, len, flags) ::send(fd, buf, len, flags | MSG_NOSIGNAL)
  #define YB_RECV(fd, buf, len, flags) ::recv(fd, buf, len, flags)
#endif
#include <string>
#include <vector>
#include <map>
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <utility>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <iostream>
#include <memory>
#include <variant>
#include <deque>
#include <set>
#include <algorithm>
#include <cctype>
#include <cstdlib>

// ═══════════════════════════════════════════════
//  基础类型别名
// ═══════════════════════════════════════════════
using Bytes = std::vector<uint8_t>;

inline void bytes_append(Bytes& dst, const Bytes& src) {
    dst.insert(dst.end(), src.begin(), src.end());
}
// ═══════════════════════════════════════════════
//  工具函数
// ═══════════════════════════════════════════════
namespace util {

// 安全字符串转整数：非法或越界时返回默认值，绝不抛异常。
// std::stoi 遇到 "abc" / 超长数字会抛 invalid_argument / out_of_range，
// 而这些输入来自配置文件与服务器返回的 URL（不可信），未捕获会直接终止进程。
inline int safe_stoi(const std::string& s, int def) {
    if (s.empty()) return def;
    try {
        return std::stoi(s);
    } catch (...) {
        return def;
    }
}

inline std::string random_id(int len = 16) {
    static const char chars[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static std::random_device rd;
    static std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(0, 61);
    std::string r;
    for (int i = 0; i < len; i++) r += chars[dis(gen)];
    return r;
}
// Python uuid.uuid4().hex → 32 字符小写 hex
inline std::string random_hex_id() {
    static const char hx[] = "0123456789abcdef";
    static std::random_device rd;
    static std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(0, 15);
    std::string r;
    for (int i = 0; i < 32; i++) r += hx[dis(gen)];
    return r;
}

// 解析图片宽高（PNG/JPEG/GIF/BMP），解析失败返回 false
inline bool parse_image_dimensions(const std::string& data, int& w, int& h) {
    w = h = 0;
    if (data.size() < 16) return false;
    // PNG: 8字节签名 + IHDR(宽高在 16-24 字节，大端)
    if (data.size() >= 24 &&
        (uint8_t)data[0] == 0x89 && (uint8_t)data[1] == 0x50 && (uint8_t)data[2] == 0x4E && (uint8_t)data[3] == 0x47) {
        w = ((uint8_t)data[16] << 24) | ((uint8_t)data[17] << 16) | ((uint8_t)data[18] << 8) | (uint8_t)data[19];
        h = ((uint8_t)data[20] << 24) | ((uint8_t)data[21] << 16) | ((uint8_t)data[22] << 8) | (uint8_t)data[23];
        return w > 0 && h > 0;
    }
    // JPEG: FF D8 FF ... 扫描 SOFn 段（C0-CF 但排除 C4/C8/CC）
    if ((uint8_t)data[0] == 0xFF && (uint8_t)data[1] == 0xD8) {
        size_t i = 2;
        while (i + 9 < data.size()) {
            if ((uint8_t)data[i] != 0xFF) { i++; continue; }
            unsigned char marker = (uint8_t)data[i + 1];
            if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
                h = ((uint8_t)data[i + 5] << 8) | (uint8_t)data[i + 6];
                w = ((uint8_t)data[i + 7] << 8) | (uint8_t)data[i + 8];
                return w > 0 && h > 0;
            }
            i += 2;
            size_t seg_len = ((uint8_t)data[i] << 8) | (uint8_t)data[i + 1];
            i += seg_len;
        }
        return false;
    }
    // GIF: GIF87a/GIF89a，宽高在 6-10 字节（小端）
    if (data.size() >= 10 &&
        data.compare(0, 3, "GIF") == 0) {
        w = (uint8_t)data[6] | ((uint8_t)data[7] << 8);
        h = (uint8_t)data[8] | ((uint8_t)data[9] << 8);
        return w > 0 && h > 0;
    }
    // BMP: "BM"，宽高在 18-26 字节（小端 int32）
    if (data.size() >= 26 && data.compare(0, 2, "BM") == 0) {
        w = (uint8_t)data[18] | ((uint8_t)data[19] << 8) | ((uint8_t)data[20] << 16) | ((uint8_t)data[21] << 24);
        h = (uint8_t)data[22] | ((uint8_t)data[23] << 8) | ((uint8_t)data[24] << 16) | ((uint8_t)data[25] << 24);
        if (h < 0) h = -h;
        return w > 0 && h > 0;
    }
    return false;
}

// URL 解码：%XX → 字符，+ → 空格
inline std::string url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size()) {
            auto hexv = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int h = hexv(s[i + 1]), l = hexv(s[i + 2]);
            if (h >= 0 && l >= 0) {
                out += (char)((h << 4) | l);
                i += 2;
                continue;
            }
            out += s[i];
        } else if (s[i] == '+') {
            out += ' ';
        } else {
            out += s[i];
        }
    }
    return out;
}

// ← 补：URL 百分号编码（非 ASCII / 保留字符 → %XX），用于构造带中文参数/路径的 URL
inline std::string url_encode(const std::string& s) {
    static const char* hexdig = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            out += '%';
            out += hexdig[(c >> 4) & 0xF];
            out += hexdig[c & 0xF];
        }
    }
    return out;
}

// ← 补：UTF-8 与宽字符互转（Windows 下中文文件名必须用宽字符 API 读写）
inline std::wstring utf8_to_wide(const std::string& s) {
#ifdef YUANBAO_PLATFORM_WINDOWS
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
#else
    std::wstring w;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0; int take = 0;
        if (c < 0x80) { cp = c; take = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; take = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; take = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; take = 4; }
        else { w += (wchar_t)s[i]; i++; continue; }
        if (i + take > s.size()) { i++; continue; }
        for (int k = 1; k < take; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        if (cp > 0xFFFF) { cp -= 0x10000; w += (wchar_t)(0xD800 + (cp >> 10)); w += (wchar_t)(0xDC00 + (cp & 0x3FF)); }
        else w += (wchar_t)cp;
        i += take;
    }
    return w;
#endif
}

inline std::string wide_to_utf8(const std::wstring& w) {
#ifdef YUANBAO_PLATFORM_WINDOWS
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
#else
    std::string s;
    for (wchar_t ch : w) {
        uint32_t cp = (uint32_t)ch;
        if (ch >= 0xD800 && ch <= 0xDBFF) {
            cp = 0x10000 + ((uint32_t)(ch - 0xD800) << 10);
        } else if (ch >= 0xDC00 && ch <= 0xDFFF) {
            cp += (uint32_t)(ch - 0xDC00);
            // 写入合成后的码点
        }
        if (cp < 0x80) s += (char)cp;
        else if (cp < 0x800) { s += (char)(0xC0 | (cp >> 6)); s += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { s += (char)(0xE0 | (cp >> 12)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
        else { s += (char)(0xF0 | (cp >> 18)); s += (char)(0x80 | ((cp >> 12) & 0x3F)); s += (char)(0x80 | ((cp >> 6) & 0x3F)); s += (char)(0x80 | (cp & 0x3F)); }
    }
    return s;
#endif
}

// ← 补：按 UTF-8 路径读取二进制文件（Windows 走宽字符 API，支持中文文件名）
inline bool read_file_utf8(const std::string& path_utf8, std::string& out) {
    std::ifstream f(std::filesystem::path(utf8_to_wide(path_utf8)), std::ios::binary);
    if (!f.good()) return false;
    out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}

inline uint64_t now_ms() {
    return yb_platform::now_ms();
}

inline std::string time_iso() {
    auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm_buf);
    return std::string(buf);
}

inline std::string current_date() {
    time_t t = time(nullptr);
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    strftime(buf, sizeof(buf), "%Y%m%d", &tm_buf);
    return std::string(buf);
}

struct MultipartPart {
    std::string name;
    std::string filename;
    std::string content_type;
    std::string data;
};

/** 解析 multipart/form-data（与前端 FormData 上传一致） */
inline bool parse_multipart(const std::string& content_type, const std::string& body,
                            std::vector<MultipartPart>& parts) {
    size_t bpos = content_type.find("boundary=");
    if (bpos == std::string::npos) return false;
    std::string boundary = "--" + content_type.substr(bpos + 9);
    while (!boundary.empty() && (boundary.back() == '\r' || boundary.back() == '\n' || boundary.back() == '"' || boundary.back() == ' '))
        boundary.pop_back();

    size_t pos = body.find(boundary);
    while (pos != std::string::npos) {
        size_t part_start = pos + boundary.size();
        if (part_start + 1 < body.size() && body[part_start] == '-' && body[part_start + 1] == '-')
            break; // 结尾 --boundary--
        if (part_start + 1 < body.size() && body[part_start] == '\r' && body[part_start + 1] == '\n')
            part_start += 2;
        size_t header_end = body.find("\r\n\r\n", part_start);
        if (header_end == std::string::npos) break;
        std::string headers = body.substr(part_start, header_end - part_start);
        size_t data_start = header_end + 4;
        size_t next_boundary = body.find(boundary, data_start);
        if (next_boundary == std::string::npos) break;

        std::string data = body.substr(data_start, next_boundary - data_start);
        if (!data.empty() && data.size() >= 2 && data.substr(data.size() - 2) == "\r\n")
            data.erase(data.size() - 2);

        MultipartPart part;
        part.content_type = "application/octet-stream";
        size_t ct = headers.find("Content-Type:");
        if (ct != std::string::npos) {
            size_t cs = ct + 13;
            while (cs < headers.size() && (headers[cs] == ' ' || headers[cs] == '\t')) cs++;
            size_t ce = headers.find("\r\n", cs);
            if (ce == std::string::npos) ce = headers.size();
            part.content_type = headers.substr(cs, ce - cs);
        }
        size_t cd = headers.find("name=\"");
        if (cd != std::string::npos) {
            size_t ns = cd + 6;
            size_t ne = headers.find('"', ns);
            if (ne != std::string::npos) part.name = headers.substr(ns, ne - ns);
        }
        size_t fn = headers.find("filename=\"");
        if (fn != std::string::npos) {
            size_t fs = fn + 10;
            size_t fe = headers.find('"', fs);
            if (fe != std::string::npos) part.filename = headers.substr(fs, fe - fs);
        }
        part.data = std::move(data);
        parts.push_back(std::move(part));

        pos = body.find(boundary, data_start);
    }
    return true;
}

} // namespace util

// ═══════════════════════════════════════════════
//  ProtoBuf 编解码（完全与 Python sender.py 一致）
// ═══════════════════════════════════════════════
namespace proto {

inline Bytes to_bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

// pb_varint: 与 Python SimpleProtobufCodec.encode_varint 一致
inline Bytes pb_varint(uint64_t v) {
    Bytes r;
    while (v > 0x7F) { r.push_back((uint8_t)((v & 0x7F) | 0x80)); v >>= 7; }
    r.push_back((uint8_t)(v & 0x7F));
    return r;
}

// pb_tag: 与 Python pb_tag(field, wire) 一致 — tag 也用 varint 编码
inline Bytes pb_tag(int fn, int wire) {
    return pb_varint((uint64_t)((fn << 3) | wire));
}

// pb_string: 与 Python pb_string(field, value) 一致
inline Bytes pb_string(int fn, const std::string& s) {
    Bytes d = to_bytes(s);
    Bytes r = pb_tag(fn, 2);
    auto lv = pb_varint(s.size());
    r.insert(r.end(), lv.begin(), lv.end());
    r.insert(r.end(), d.begin(), d.end());
    return r;
}

// pb_uint32: 与 Python pb_uint32(field, value) 一致
inline Bytes pb_uint32(int fn, uint32_t v) {
    Bytes r = pb_tag(fn, 0);
    auto vi = pb_varint(v);
    r.insert(r.end(), vi.begin(), vi.end());
    return r;
}

// pb_msg: 与 Python pb_msg(field, inner) 一致
inline Bytes pb_msg(int fn, const Bytes& inner) {
    Bytes r = pb_tag(fn, 2);
    auto lv = pb_varint(inner.size());
    r.insert(r.end(), lv.begin(), lv.end());
    r.insert(r.end(), inner.begin(), inner.end());
    return r;
}

// 兼容旧接口
inline Bytes encode_string(int fn, const std::string& s) { return pb_string(fn, s); }
inline Bytes encode_uint32(int fn, uint32_t v) { return pb_uint32(fn, v); }
inline Bytes encode_message(int fn, const Bytes& d) { return pb_msg(fn, d); }

// ==================== Protobuf 解码器 ====================
struct PBField {
    int fn = 0;
    int wire = 0;
    uint64_t varint_val = 0;
    std::string str_val;
    Bytes bytes_val;
    std::vector<PBField> sub_fields;  // 嵌套消息
};

// 从字节数组解码 varint，返回解码值和消耗的字节数
inline std::pair<uint64_t, size_t> decode_varint(const uint8_t* d, size_t max_len) {
    uint64_t v = 0; size_t i = 0; int shift = 0;
    while (i < max_len) { v |= ((uint64_t)(d[i] & 0x7F)) << shift; i++; if (!(d[i-1] & 0x80)) break; shift += 7; }
    return {v, i};
}

// 解析单个 protobuf 消息，返回字段列表
inline std::vector<PBField> decode_pb_message(const uint8_t* d, size_t len) {
    std::vector<PBField> fields;
    size_t pos = 0;
    while (pos < len) {
        auto [tag_raw, tag_len] = decode_varint(d + pos, len - pos);
        pos += tag_len;
        if (tag_raw == 0 && tag_len == 1 && d[pos - 1] == 0) break;
        int fn = (int)(tag_raw >> 3);
        int wire = (int)(tag_raw & 0x07);
        
        PBField f; f.fn = fn; f.wire = wire;
        if (wire == 0) {  // varint
            auto [v, vl] = decode_varint(d + pos, len - pos);
            f.varint_val = v; pos += vl;
        } else if (wire == 2) {  // length-delimited
            auto [vlen, vlen_len] = decode_varint(d + pos, len - pos);
            pos += vlen_len;
            size_t slen = (size_t)vlen;
            if (pos + slen <= len) {
                // 始终保留原始字节（字符串字段可能被误判为嵌套消息，导致 cmd 丢失）
                f.bytes_val = Bytes(d + pos, d + pos + slen);
                // 尝试作为嵌套消息解析
                auto sub = decode_pb_message(d + pos, slen);
                if (!sub.empty()) { f.sub_fields = std::move(sub); }
                pos += slen;
            }
        } else { break; }  // 不支持的类型
        
        fields.push_back(std::move(f));
    }
    return fields;
}

// 从字段列表中按字段号查找子字段
inline const PBField* find_field(const std::vector<PBField>& fields, int fn) {
    for (auto& f : fields) if (f.fn == fn) return &f;
    return nullptr;
}

// 解码后的 ConnMsg 结构
struct DecodedMsg {
    int cmd_type = 0;
    std::string cmd, msg_id, module;
    uint32_t seq_no = 0;
    Bytes data;  // field 2 的原始 bytes (push 消息是 JSON 字符串)
};

// 直接从二进制数据中按 tag 提取指定 field 的 bytes
inline Bytes extract_field_bytes(const uint8_t* d, size_t len, int target_fn, int target_wire = 2) {
    size_t pos = 0;
    while (pos < len) {
        auto [tag_raw, tag_len] = decode_varint(d + pos, len - pos);
        pos += tag_len;
        int fn = (int)(tag_raw >> 3);
        int wire = (int)(tag_raw & 0x07);
        
        if (wire == 0) {
            auto [v, vl] = decode_varint(d + pos, len - pos); pos += vl;
            if (fn == target_fn && target_wire == 0) return {(uint8_t)(v & 0xFF)};
        } else if (wire == 2) {
            auto [vlen, vlen_len] = decode_varint(d + pos, len - pos);
            pos += vlen_len;
            size_t slen = (size_t)vlen;
            if (pos + slen <= len) {
                if (fn == target_fn && target_wire == 2) return Bytes(d + pos, d + pos + slen);
                pos += slen;
            } else break;
        } else { break; }
    }
    return {};
}

inline DecodedMsg decode_conn_msg(const Bytes& payload) {
    DecodedMsg m;
    
    // 方式1: 有 ConnMsg 外包装 (field 1 = Head, field 2 = Data)
    auto head_bytes = extract_field_bytes(payload.data(), payload.size(), 1);
    if (!head_bytes.empty()) {
        auto hf = decode_pb_message(head_bytes.data(), head_bytes.size());
        auto* ct = find_field(hf, 1); if (ct) m.cmd_type = (int)ct->varint_val;
        auto* cm = find_field(hf, 2); if (cm) m.cmd = cm->bytes_val.empty() ? cm->str_val : std::string(cm->bytes_val.begin(), cm->bytes_val.end());
        auto* sn = find_field(hf, 3); if (sn) m.seq_no = (uint32_t)sn->varint_val;
        auto* mi = find_field(hf, 4); if (mi) m.msg_id = mi->bytes_val.empty() ? mi->str_val : std::string(mi->bytes_val.begin(), mi->bytes_val.end());
        auto* mo = find_field(hf, 5); if (mo) m.module = mo->bytes_val.empty() ? mo->str_val : std::string(mo->bytes_val.begin(), mo->bytes_val.end());
        m.data = extract_field_bytes(payload.data(), payload.size(), 2);
        return m;
    }
    
    // 方式2: 无 ConnMsg 外包装，数据直接就是 Head
    // (某些响应如 auth-bind 响应直接发送 Head)
    auto hf = decode_pb_message(payload.data(), payload.size());
    auto* ct = find_field(hf, 1); if (ct) m.cmd_type = (int)ct->varint_val;
    auto* cm = find_field(hf, 2); if (cm) m.cmd = cm->bytes_val.empty() ? cm->str_val : std::string(cm->bytes_val.begin(), cm->bytes_val.end());
    auto* sn = find_field(hf, 3); if (sn) m.seq_no = (uint32_t)sn->varint_val;
    auto* mi = find_field(hf, 4); if (mi) m.msg_id = mi->bytes_val.empty() ? mi->str_val : std::string(mi->bytes_val.begin(), mi->bytes_val.end());
    auto* mo = find_field(hf, 5); if (mo) m.module = mo->bytes_val.empty() ? mo->str_val : std::string(mo->bytes_val.begin(), mo->bytes_val.end());
    
    return m;
}

inline std::string base64_encode(const unsigned char* d, size_t len) {
    static const char* b64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string r;
    for (size_t i = 0; i < len; i += 3) {
        int b = (d[i] << 16);
        if (i + 1 < len) b |= d[i + 1] << 8;
        if (i + 2 < len) b |= d[i + 2];
        r += b64[(b >> 18) & 63];
        r += b64[(b >> 12) & 63];
        r += i + 1 < len ? b64[(b >> 6) & 63] : '=';
        r += i + 2 < len ? b64[b & 63] : '=';
    }
    return r;
}

struct WSFrame {
    bool fin = true;
    uint8_t opcode = 1;
    bool mask = false;
    size_t payload_len = 0;
    Bytes payload;
    Bytes mask_key;
};

inline WSFrame parse_ws_frame(const uint8_t* data, size_t len, size_t& pos) {
    WSFrame f;
    pos = 0;
    if (pos + 2 > len) return f;
    f.fin = (data[pos] & 0x80) != 0;
    f.opcode = data[pos] & 0x0F;
    pos++;
    uint8_t b = data[pos++];
    f.mask = (b & 0x80) != 0;
    f.payload_len = b & 0x7F;
    if (f.payload_len == 126) {
        if (pos + 2 > len) { pos = 0; return f; }
        f.payload_len = ((size_t)data[pos] << 8) | data[pos + 1];
        pos += 2;
    } else if (f.payload_len == 127) {
        if (pos + 8 > len) { pos = 0; return f; }
        f.payload_len = 0;
        for (int i = 0; i < 8; i++)
            f.payload_len = (f.payload_len << 8) | data[pos++];
    }
    if (f.mask && pos + 4 > len) { pos = 0; return f; }  // 数据不足
    if (f.mask) {
        f.mask_key = Bytes(data + pos, data + pos + 4);
        pos += 4;
    }
    if (pos + f.payload_len > len) { pos = 0; return f; }  // 数据不足，等更多数据
    f.payload = Bytes(data + pos, data + pos + f.payload_len);
    pos += f.payload_len;
    if (f.mask)
        for (size_t i = 0; i < f.payload.size(); i++)
            f.payload[i] ^= f.mask_key[i % 4];
    return f;
}

inline Bytes build_ws_frame(uint8_t opcode, const Bytes& payload, bool client_frame = true) {
    Bytes frame;
    frame.push_back((uint8_t)(0x80 | opcode));
    size_t plen = payload.size();
    if (client_frame) {
        // 客户端帧必须 mask
        if (plen < 126) {
            frame.push_back((uint8_t)(plen | 0x80));
        } else if (plen < 65536) {
            frame.push_back((uint8_t)(126 | 0x80));
            frame.push_back((uint8_t)((plen >> 8) & 0xFF));
            frame.push_back((uint8_t)(plen & 0xFF));
        } else {
            frame.push_back((uint8_t)(127 | 0x80));
            for (int i = 7; i >= 0; i--)
                frame.push_back((uint8_t)((plen >> (i * 8)) & 0xFF));
        }
        // 生成 4 字节 mask key
        uint8_t mask[4];
        static std::mt19937 rng(std::random_device{}());
        for (int i = 0; i < 4; i++) mask[i] = (uint8_t)(rng() & 0xFF);
        frame.insert(frame.end(), mask, mask + 4);
        // mask 数据
        for (size_t i = 0; i < plen; i++)
            frame.push_back(payload[i] ^ mask[i % 4]);
    } else {
        if (plen < 126) {
            frame.push_back((uint8_t)plen);
        } else if (plen < 65536) {
            frame.push_back(126);
            frame.push_back((uint8_t)((plen >> 8) & 0xFF));
            frame.push_back((uint8_t)(plen & 0xFF));
        } else {
            frame.push_back(127);
            for (int i = 7; i >= 0; i--)
                frame.push_back((uint8_t)((plen >> (i * 8)) & 0xFF));
        }
        frame.insert(frame.end(), payload.begin(), payload.end());
    }
    return frame;
}

// ── 消息编码辅助 ──
inline Bytes encode_conn_head(int cmd_type, const std::string& cmd,
                              uint32_t seq_no, const std::string& msg_id,
                              const std::string& module) {
    Bytes r;
    bytes_append(r, encode_uint32(1, (uint32_t)cmd_type));
    bytes_append(r, encode_string(2, cmd));
    bytes_append(r, encode_uint32(3, seq_no));
    bytes_append(r, encode_string(4, msg_id));
    bytes_append(r, encode_string(5, module));
    return r;
}

inline Bytes encode_conn_msg(const Bytes& head, const Bytes& body = {}) {
    Bytes r = encode_message(1, head);
    if (!body.empty()) bytes_append(r, encode_message(2, body));
    return r;
}

inline Bytes encode_text_elem(const std::string& text) {
    Bytes content = encode_string(1, text);
    Bytes elem = encode_string(1, "TIMTextElem");
    bytes_append(elem, encode_message(2, content));
    return elem;
}

inline Bytes encode_face_elem(const std::string& sticker_json) {
    Bytes mc;
    bytes_append(mc, encode_uint32(9, 0));
    bytes_append(mc, encode_string(4, sticker_json));
    Bytes elem = encode_string(1, "TIMFaceElem");
    bytes_append(elem, encode_message(2, mc));
    return elem;
}

inline Bytes encode_image_elem(const std::string& url, const std::string& uuid = "",
                               int size = 0, int w = 0, int h = 0) {
    // 与 Python encode_tim_image_elem 完全一致
    Bytes img_info;
    bytes_append(img_info, encode_uint32(1, 1));
    bytes_append(img_info, encode_uint32(2, (uint32_t)size));
    bytes_append(img_info, encode_uint32(3, (uint32_t)w));
    bytes_append(img_info, encode_uint32(4, (uint32_t)h));
    bytes_append(img_info, encode_string(5, url));
    Bytes mc;
    // ← 对齐 Python 实际发图路径 _build_image_elem（sender.py 1860-1875）：
    //   msg_content: field 2=uuid, field 3=image_format, field 8=image_info_array
    if (!uuid.empty()) bytes_append(mc, encode_string(2, uuid));
    bytes_append(mc, encode_uint32(3, 255));
    bytes_append(mc, encode_message(8, img_info));
    Bytes elem = encode_string(1, "TIMImageElem");
    bytes_append(elem, encode_message(2, mc));
    return elem;
}

inline Bytes encode_file_elem(const std::string& url, const std::string& uuid = "",
                              int file_size = 0, const std::string& file_name = "") {
    // 与 Python encode_tim_file_elem 完全一致
    Bytes mc;
    if (!uuid.empty()) bytes_append(mc, encode_string(2, uuid));
    bytes_append(mc, encode_string(10, url));
    if (file_size > 0) bytes_append(mc, encode_uint32(11, (uint32_t)file_size));
    if (!file_name.empty()) bytes_append(mc, encode_string(12, file_name));
    Bytes elem = encode_string(1, "TIMFileElem");
    bytes_append(elem, encode_message(2, mc));
    return elem;
}

/** JSON 字符串转义（ensure_ascii 模式，与 Python json.dumps 默认一致） */
inline std::string json_escape_str(const std::string& s) {
    static const char* hexdig = "0123456789abcdef";
    std::string r;
    r.reserve(s.size() + 8);
    size_t i = 0;
    auto append_hex4 = [&](uint32_t cp) {
        r += "\\u";
        r += hexdig[(cp >> 12) & 0xF];
        r += hexdig[(cp >> 8) & 0xF];
        r += hexdig[(cp >> 4) & 0xF];
        r += hexdig[cp & 0xF];
    };
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') { r += "\\\""; i++; }
        else if (c == '\\') { r += "\\\\"; i++; }
        else if (c == '\n') { r += "\\n"; i++; }
        else if (c == '\r') { r += "\\r"; i++; }
        else if (c == '\t') { r += "\\t"; i++; }
        else if (c < 0x20) { append_hex4(c); i++; }
        else if (c < 0x80) { r += (char)c; i++; }
        else {
            // UTF-8 解码 → Unicode 码点，再 \uXXXX 转义（Python ensure_ascii）
            uint32_t cp = 0;
            int n = 0;
            if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 1; }
            else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 2; }
            else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 3; }
            else { append_hex4(c); i++; continue; }
            bool ok = true;
            for (int k = 1; k <= n; k++) {
                if (i + (size_t)k >= s.size()) { ok = false; break; }
                unsigned char cc = (unsigned char)s[i + (size_t)k];
                if ((cc & 0xC0) != 0x80) { ok = false; break; }
                cp = (cp << 6) | (cc & 0x3F);
            }
            if (!ok) { append_hex4(c); i++; continue; }
            if (cp < 0x10000) append_hex4(cp);
            else {
                // 增补平面：编码为代理对（与 Python json.dumps 一致）
                cp -= 0x10000;
                uint32_t hi = 0xD800 + (cp >> 10);
                uint32_t lo = 0xDC00 + (cp & 0x3FF);
                append_hex4(hi); append_hex4(lo);
            }
            i += (size_t)n + 1;
        }
    }
    return r;
}

/** @某人的 TIMCustomElem（与 Python _build_at_message 完全一致） */
inline Bytes encode_at_custom_elem(const std::string& user_id, const std::string& display_name = "") {
    std::string disp = display_name.empty() ? user_id : display_name;
    // Python: json.dumps({"elem_type": 1002, "text": f"@{display_name}", "user_id": at_user_id})
    // 默认 ensure_ascii=True + 带空格分隔符
    std::string at_data = "{\"elem_type\": 1002, \"text\": \"@" + json_escape_str(disp)
                          + "\", \"user_id\": \"" + json_escape_str(user_id) + "\"}";
    Bytes content = encode_string(4, at_data);
    Bytes elem = encode_string(1, "TIMCustomElem");
    bytes_append(elem, encode_message(2, content));
    return elem;
}

/** @某人 + 文本 群消息（与 Python _build_at_message 一致，多个 field 6） */
inline Bytes encode_send_group_at_msg(const std::string& msg_id,
                                      const std::string& group_code,
                                      const std::string& from_account,
                                      const std::string& text,
                                      const std::string& user_id,
                                      const std::string& display_name = "") {
    Bytes body;
    bytes_append(body, encode_string(1, msg_id));
    bytes_append(body, encode_string(2, group_code));
    bytes_append(body, encode_string(3, from_account));
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 4294967295);
    bytes_append(body, encode_string(5, std::to_string(rnd)));
    bytes_append(body, encode_message(6, encode_at_custom_elem(user_id, display_name)));
    // ← 修复：text 为空（纯 @ 不跟内容）时不再追加空文本元素，与 Python 一致
    if (!text.empty()) bytes_append(body, encode_message(6, encode_text_elem(text)));
    return body;
}

/** 有序消息片段：type 0=文本, 1=@（保持 @ 在输入时的原始位置） */
struct SendPart {
    int type = 0;          // 0=text, 1=at
    std::string text;      // type=0 时的文本
    std::string user_id;   // type=1 时的被 @ 用户
    std::string display;   // type=1 时的展示昵称
};

/** 按顺序编码 text/at 片段为群消息（@ 位置保持，多个 field 6） */
inline Bytes encode_send_group_parts_msg(const std::string& msg_id,
                                         const std::string& group_code,
                                         const std::string& from_account,
                                         const std::vector<SendPart>& parts) {
    Bytes body;
    bytes_append(body, encode_string(1, msg_id));
    bytes_append(body, encode_string(2, group_code));
    bytes_append(body, encode_string(3, from_account));
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 4294967295);
    bytes_append(body, encode_string(5, std::to_string(rnd)));
    for (auto& p : parts) {
        if (p.type == 1)
            bytes_append(body, encode_message(6, encode_at_custom_elem(p.user_id, p.display)));
        else if (!p.text.empty())
            bytes_append(body, encode_message(6, encode_text_elem(p.text)));
    }
    return body;
}

/** 批量 @ 多人 + 文本 群消息（与 Python _build_multi_at_message 一致） */
inline Bytes encode_send_group_multi_at_msg(const std::string& msg_id,
                                            const std::string& group_code,
                                            const std::string& from_account,
                                            const std::string& text,
                                            const std::vector<std::pair<std::string, std::string>>& at_users) {
    Bytes body;
    bytes_append(body, encode_string(1, msg_id));
    bytes_append(body, encode_string(2, group_code));
    bytes_append(body, encode_string(3, from_account));
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 4294967295);
    bytes_append(body, encode_string(5, std::to_string(rnd)));
    for (auto& u : at_users)
        bytes_append(body, encode_message(6, encode_at_custom_elem(u.first, u.second)));
    // ← 修复：text 为空（纯 @ 不跟内容）时不再追加空文本元素，与 Python 一致
    if (!text.empty()) bytes_append(body, encode_message(6, encode_text_elem(text)));
    return body;
}

inline Bytes encode_send_group_msg(const std::string& msg_id,
                                    const std::string& group_code,
                                    const std::string& from_account,
                                    const std::string& text,
                                    const std::string& ref_msg_id = "",
                                    const std::string& at_user = "",
                                    const std::string& at_nick = "") {
    // 与 Python encode_send_group_req / _build_reply_msg(at) 一致
    Bytes body;
    bytes_append(body, encode_string(1, msg_id));
    bytes_append(body, encode_string(2, group_code));
    bytes_append(body, encode_string(3, from_account));
    bytes_append(body, encode_string(4, ""));  // 空字符串
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 4294967295);
    bytes_append(body, encode_string(5, std::to_string(rnd)));  // string 类型!
    if (!at_user.empty())
        bytes_append(body, encode_message(6, encode_at_custom_elem(at_user, at_nick)));
    bytes_append(body, encode_message(6, encode_text_elem(text)));
    bytes_append(body, encode_string(7, ref_msg_id));  // 引用消息ID（或空）
    return body;
}

inline Bytes encode_send_c2c_msg(const std::string& msg_id,
                                  const std::string& to_account,
                                  const std::string& from_account,
                                  const std::string& text) {
    Bytes body;
    bytes_append(body, encode_string(1, msg_id));
    bytes_append(body, encode_string(2, to_account));
    bytes_append(body, encode_string(3, from_account));
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000000);
    bytes_append(body, encode_uint32(4, rnd));
    bytes_append(body, encode_message(5, encode_text_elem(text)));
    return body;
}

inline Bytes encode_sticker_group_msg(const std::string& msg_id,
                                       const std::string& group_code,
                                       const std::string& from_account,
                                       const std::string& sticker_json,
                                       const std::string& at_user = "",
                                       const std::string& at_nick = "",
                                       const std::string& text = "") {
    // 与 Python _build_sticker_msg / _build_sticker_with_at_msg 一致：
    // field 1 msg_id / 2 group / 3 from / 5 random(str) / 6 元素列表（无 field 4、7）
    Bytes body;
    bytes_append(body, encode_string(1, msg_id));
    bytes_append(body, encode_string(2, group_code));
    bytes_append(body, encode_string(3, from_account));
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000000);
    bytes_append(body, encode_string(5, std::to_string(rnd)));  // string 类型，与文字消息一致
    if (!at_user.empty())
        bytes_append(body, encode_message(6, encode_at_custom_elem(at_user, at_nick)));
    bytes_append(body, encode_message(6, encode_face_elem(sticker_json)));
    if (!text.empty())
        bytes_append(body, encode_message(6, encode_text_elem(text)));
    return body;
}

inline Bytes encode_auth_bind(const std::string& bot_id, const std::string& token) {
    // 与 Python sender.py 完全一致: biz_id + auth_info + device_info
    Bytes auth_info;
    bytes_append(auth_info, encode_string(1, bot_id));
    bytes_append(auth_info, encode_string(2, "web"));
    bytes_append(auth_info, encode_string(3, token));
    Bytes device_info;
    bytes_append(device_info, encode_string(1, "2.0.1"));
    bytes_append(device_info, encode_string(2, "Linux"));
    bytes_append(device_info, encode_string(3, "2026.3.23-2"));
    bytes_append(device_info, encode_string(4, "16"));
    Bytes data;
    bytes_append(data, encode_string(1, "ybBot"));
    bytes_append(data, encode_message(2, auth_info));
    bytes_append(data, encode_message(3, device_info));
    return data;
}

// ── 回复状态心跳（EnumHeartbeat: RUNNING=1 / FINISH=2）──
// 控制元宝客户端里的"加载中/思考中"气泡：RUNNING 点亮（每 2s 续发），FINISH 收起。
// SendGroupHeartbeatReq: 1=from_account 2=to_account 3=group_code 4=send_time(int64) 5=heartbeat
inline Bytes encode_send_group_heartbeat(const std::string& from, const std::string& to,
                                         const std::string& group, int64_t send_time, int heartbeat) {
    Bytes d;
    bytes_append(d, encode_string(1, from));
    bytes_append(d, encode_string(2, to));
    bytes_append(d, encode_string(3, group));
    Bytes st = pb_tag(4, 0);
    auto sv = pb_varint((uint64_t)send_time);
    st.insert(st.end(), sv.begin(), sv.end());
    bytes_append(d, st);
    bytes_append(d, pb_uint32(5, (uint32_t)heartbeat));
    return d;
}

// SendPrivateHeartbeatReq: 1=from_account 2=to_account 3=heartbeat
inline Bytes encode_send_private_heartbeat(const std::string& from, const std::string& to, int heartbeat) {
    Bytes d;
    bytes_append(d, encode_string(1, from));
    bytes_append(d, encode_string(2, to));
    bytes_append(d, pb_uint32(3, (uint32_t)heartbeat));
    return d;
}

} // namespace proto

// ═══════════════════════════════════════════════
//  SHA1 手写实现 (无外部依赖)
// ═══════════════════════════════════════════════
inline void sha1_raw(const uint8_t* input, size_t ilen, uint8_t output[20]) {
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    // ← 修复：SHA1 用循环左移（ROTL），原实现误用右旋导致所有 SHA1 结果错误
    auto rotl = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };

    size_t padded = ((ilen + 8) / 64 + 1) * 64;
    std::vector<uint8_t> dat(padded, 0);
    memcpy(dat.data(), input, ilen);
    dat[ilen] = 0x80;
    uint64_t bits = ilen * 8;
    for (int i = 0; i < 8; i++)
        dat[padded - 1 - i] = (uint8_t)((bits >> (i * 8)) & 0xFF);

    for (size_t chunk = 0; chunk < padded; chunk += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)dat[chunk + i * 4] << 24) | ((uint32_t)dat[chunk + i * 4 + 1] << 16) |
                   ((uint32_t)dat[chunk + i * 4 + 2] << 8) | dat[chunk + i * 4 + 3];
        for (int i = 16; i < 80; i++)
            w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | (~b & d); k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
            else             { f = b ^ c ^ d; k = 0xCA62C1D6; }
            uint32_t temp = rotl(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rotl(b, 30); b = a; a = temp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    for (int i = 0; i < 5; i++) {
        output[i * 4]     = (uint8_t)((h[i] >> 24) & 0xFF);
        output[i * 4 + 1] = (uint8_t)((h[i] >> 16) & 0xFF);
        output[i * 4 + 2] = (uint8_t)((h[i] >> 8) & 0xFF);
        output[i * 4 + 3] = (uint8_t)(h[i] & 0xFF);
    }
}

inline std::string sha1_hex(const std::string& s) {
    uint8_t out[20];
    sha1_raw((const uint8_t*)s.data(), s.size(), out);
    char buf[41];
    for (int i = 0; i < 20; i++) sprintf(buf + i * 2, "%02x", out[i]);
    return std::string(buf, 40);
}

/** HMAC-SHA1 十六进制（基于手写 SHA1，无外部依赖；用于腾讯云 COS 签名） */
inline std::string hmac_sha1_hex(const std::string& key, const std::string& data) {
    uint8_t k[64] = {0};
    size_t keylen = key.size();
    if (keylen > 64) {
        uint8_t kh[20];
        sha1_raw((const uint8_t*)key.data(), keylen, kh);
        memcpy(k, kh, 20);
    } else {
        memcpy(k, key.data(), keylen);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5c;
    }
    std::vector<uint8_t> inner;
    inner.insert(inner.end(), ipad, ipad + 64);
    inner.insert(inner.end(), data.begin(), data.end());
    uint8_t ih[20];
    sha1_raw(inner.data(), inner.size(), ih);
    std::vector<uint8_t> outer;
    outer.insert(outer.end(), opad, opad + 64);
    outer.insert(outer.end(), ih, ih + 20);
    uint8_t oh[20];
    sha1_raw(outer.data(), outer.size(), oh);
    char buf[41];
    for (int i = 0; i < 20; i++) sprintf(buf + i * 2, "%02x", oh[i]);
    return std::string(buf, 40);
}

// ═══════════════════════════════════════════════
//  JSON (轻量无依赖实现)
// ═══════════════════════════════════════════════
struct JsonVal {
    std::variant<std::monostate, std::string, double, bool> v;
    std::map<std::string, JsonVal> obj;
    std::vector<JsonVal> arr;

    bool is_string() const { return v.index() == 1; }
    bool is_number() const { return v.index() == 2; }
    bool is_bool() const   { return v.index() == 3; }
    bool is_null() const   { return v.index() == 0; }
    bool empty() const     { return obj.empty() && arr.empty() && v.index() == 0; }

    std::string asString() const { return is_string() ? std::get<1>(v) : ""; }
    int         asInt()    const { return (int)asDouble(); }
    double      asDouble() const { return is_number() ? std::get<2>(v) : 0.0; }
    bool        asBool()   const { return is_bool() ? std::get<3>(v) : false; }

    const JsonVal& operator[](const std::string& k) const {
        static JsonVal nil;
        auto it = obj.find(k);
        return it != obj.end() ? it->second : nil;
    }
    JsonVal& operator[](const std::string& k) { return obj[k]; }

    const JsonVal& operator[](size_t i) const {
        static JsonVal nil;
        return i < arr.size() ? arr[i] : nil;
    }
    JsonVal& operator[](size_t i) {
        if (i >= arr.size()) arr.resize(i + 1);
        return arr[i];
    }

    size_t size() const { return arr.empty() ? obj.size() : arr.size(); }

    JsonVal& operator=(const std::string& s) { v = s; obj.clear(); arr.clear(); return *this; }
    JsonVal& operator=(const char* s)        { v = std::string(s ? s : ""); obj.clear(); arr.clear(); return *this; }
    JsonVal& operator=(double d)             { v = d; obj.clear(); arr.clear(); return *this; }
    JsonVal& operator=(bool b)               { v = b; obj.clear(); arr.clear(); return *this; }
    JsonVal& operator=(int i)                { v = (double)i; obj.clear(); arr.clear(); return *this; }
};

std::string json_quote(const std::string& s);
std::string json_compact(const JsonVal& v);
bool        json_parse(const std::string& s, JsonVal& out);

// ═══════════════════════════════════════════════
//  HTTP 请求 / 响应
// ═══════════════════════════════════════════════
struct HttpRequest {
    std::string method, path, version, body;
    std::map<std::string, std::string> headers;
    std::map<std::string, std::string> query_params;
};

struct HttpResponse {
    std::string version = "HTTP/1.1";
    int status = 200;
    std::string status_text = "OK";
    std::map<std::string, std::string> headers;
    std::string body;
    Bytes body_bytes;

    HttpResponse() {}
    HttpResponse& status_code(int s, const std::string& t = "") {
        status = s; status_text = t; return *this;
    }
    HttpResponse& json(const std::string& b) {
        body = b;
        headers["Content-Type"] = "application/json; charset=utf-8";
        headers["Access-Control-Allow-Origin"] = "*";
        return *this;
    }
    HttpResponse& js(const std::string& b) {
        body = b;
        headers["Content-Type"] = "application/javascript; charset=utf-8";
        return *this;
    }
    HttpResponse& html(const std::string& b) {
        body = b;
        headers["Content-Type"] = "text/html; charset=utf-8";
        return *this;
    }
    HttpResponse& css(const std::string& c) {
        body = c;
        headers["Content-Type"] = "text/css; charset=utf-8";
        return *this;
    }
    HttpResponse& not_found() {
        return status_code(404, "Not Found").json("{\"error\":\"not found\"}");
    }
    HttpResponse& bad_request() {
        return status_code(400, "Bad Request").json("{\"error\":\"bad request\"}");
    }
};


// ═══════════════════════════════════════════════
//  消息日志
// ═══════════════════════════════════════════════
class MessageLogger {
public:
    std::string base_dir;
    std::atomic<uint64_t> total_written{0};
    std::atomic<bool> running_{true};
    std::atomic<bool> enabled{true};   // 消息记录总开关（可在设置中动态切换）
    mutable std::mutex mu_;
    std::deque<std::string> queue_;
    std::thread writer_;
    std::string today_date_;

    MessageLogger(const std::string& dir = "./logs");
    ~MessageLogger();

    void log(const JsonVal& msg);
    void log_raw(const std::string& line);
    void stop();
    void clear_all();   // 清空待写队列并删除所有已写入的日志文件

    size_t pending_count() const;
    int64_t today_jsonl_size() const;
    int64_t today_txt_size() const;
    int64_t total_size() const;

private:
    std::string current_date();
    void write_loop();
    void flush(const std::vector<std::string>& buf);
};

// ═══════════════════════════════════════════════
//  刷屏引擎
// ═══════════════════════════════════════════════
namespace flood {

enum class FloodMode {
    RANDOM = 0, FULLWIDTH, MOCK, ZALGO, REPEAT, ALTERNATE, EMOJI,
    GHOST, MATRIX, EARTHQUAKE, BUBBLE, FIREWORK, RAINBOW, STORM, TSUNAMI, QUANTUM
};

struct FloodTask {
    std::string text;
    int count = 10;
    int delay_ms = 50;
    int batch_size = 3;
    FloodMode mode = FloodMode::RANDOM;
    std::string group_code;
    std::atomic<bool> cancelled{false};
    uint64_t created_at = 0;
    std::atomic<int> sent{0};
    std::atomic<bool> running{false};

    // atomic 成员不可拷贝，需显式定义
    FloodTask() = default;
    FloodTask(const FloodTask& o)
        : text(o.text), count(o.count), delay_ms(o.delay_ms),
          batch_size(o.batch_size), mode(o.mode), group_code(o.group_code),
          cancelled(o.cancelled.load()), created_at(o.created_at),
          sent(o.sent.load()), running(o.running.load()) {}
};

struct FloodStats {
    int total_tasks = 0;
    int total_sent = 0;
    int active_tasks = 0;
    double avg_speed = 0;
};

std::string transform_text(const std::string& text, FloodMode mode);

class FloodEngine {
public:
    std::function<void(const std::string& group, const std::string& msg)> sender_;
    mutable std::mutex mu_;
    std::map<std::string, std::shared_ptr<FloodTask>> tasks_;
    FloodStats stats_;
    // 正在运行的刷屏线程数：任务线程是 detach 的，销毁前必须等它们退出，
    // 否则线程会继续访问已释放的 this（use-after-free）。
    std::atomic<int> active_threads_{0};
    // 累计发送条数：由多个任务线程并发自增，必须原子（原来写在 stats_ 里是无锁 int +=，数据竞争）
    std::atomic<int> total_sent_{0};

    std::string create_task(const FloodTask& task);
    void cancel_task(const std::string& id);
    std::string get_task_status(const std::string& id);
    std::string list_tasks();
    FloodStats get_stats() const;
    void shutdown();   // 取消全部任务并等待线程退出
};

} // namespace flood

// ═══════════════════════════════════════════════
//  贴纸库
// ═══════════════════════════════════════════════
class StickerLibrary {
public:
    std::map<std::string, std::string> stickers;
    std::map<std::string, std::string> icons;  // 贴纸名称 → ico 文件名（UTF-8，如 "01_六六六.ico"）
    StickerLibrary();
    std::string find_by_name(const std::string& name) const;
    void scan_icons(const std::string& dir);   // 扫描 ico 目录，按名称（去"数字_"前缀）建立映射
    std::string icon_file(const std::string& name) const;  // 返回对应 ico 文件名，无则空
    size_t icon_count() const { return icons.size(); }
};

// ═══════════════════════════════════════════════
//  大模型 API 配置
// ═══════════════════════════════════════════════

// ═══════════════════════════════════════════════
//  Bot 配置
// ═══════════════════════════════════════════════
// 单个 Bot 的凭证与监听配置（多 Bot 支持）
struct BotEntry {
    std::string name;         // 显示名（默认取 app_key 前 8 位）
    std::string app_key, app_secret;
    std::string yuanbao_id;
    std::vector<std::string> listen_groups;
};

#include <functional>

// =====================================================================
//  QQ Bot 通道（QQ 开放平台 Bot API v2）
//  鉴权：AppID + AppSecret → AccessToken（HTTP，自动续期）
//  收消息：WebSocket 网关（op10 Hello → op2 Identify → op1 心跳 → op0 Dispatch）
//  发消息：HTTP POST /v2/users|groups/{openid}/messages
// =====================================================================
struct QQBotConfig {
    bool enabled = false;
    std::string app_id;
    std::string app_secret;
    long long intents = 33554432;   // 1<<25：群聊 + C2C 消息事件
};

class QQBotChannel {
public:
    QQBotChannel() = default;
    ~QQBotChannel();

    void configure(const QQBotConfig& c);
    bool start();
    void stop();
    bool connected() const { return connected_.load(); }
    std::string status_text() const;
    std::string status_json() const;
    long long msg_count() const { return msg_count_.load(); }
    bool send_text(const std::string& target, const std::string& text, bool is_group);
    // 富媒体（依据官方示例 botpy examples/demo_group_reply_file.py）：
    //   file_path 非空 → 读文件转 Base64 走 file_data；否则用 media_url 走 url
    //   file_type: 1图片 2视频 3语音 4文件；发送时自动带 msg_id（被动回复）
    bool send_media(const std::string& target, const std::string& media_url,
                    const std::string& file_path, int file_type, bool is_group, std::string& err);
    bool send_text_reply(const std::string& target, const std::string& text,
                         const std::string& msg_id, int msg_seq, bool is_group);
    // 透传任意消息体（markdown/keyboard/ark/embed 等高级消息）；自动补 msg_id 走被动回复
    bool send_raw(const std::string& target, bool is_group,
                  const std::string& payload_json, std::string& err);
    void set_message_handler(std::function<void(const std::string&, const JsonVal&)> cb) {
        on_message_ = std::move(cb);
    }

private:
    bool refresh_token_locked(bool force);
    std::string token_snapshot();
    bool ws_open();
    void ws_close();
    bool ws_send_text(const std::string& text);
    void run();
    void handle_payload(const std::string& text);
    bool http_send(const std::string& target, const std::string& content, bool is_group,
                   std::string& err);

    QQBotConfig cfg_;
    mutable std::mutex mu_;
    std::string token_;
    long long token_expire_at_ = 0;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::thread th_;
    int fd_ = -1;
#ifndef YUANBAO_NO_OPENSSL
    SSL* ssl_ = nullptr;
    SSL_CTX* ssl_ctx_ = nullptr;
#endif
    int last_seq_ = 0;
    std::map<std::string, std::string> last_msg_ids_;   // target -> 最近入站 msg_id（被动回复用）
    std::map<std::string, int> msg_seq_;                // target -> 被动回复序号
    int hb_interval_ms_ = 41250;
    long long next_hb_ms_ = 0;
    std::string status_ = "未启动";
    std::atomic<long long> msg_count_{0};
    std::function<void(const std::string&, const JsonVal&)> on_message_;
};

// =====================================================================
//  微信 ClawBot 通道（依据 openclaw-weixin 官方协议文档）
//  登录：扫码（get_bot_qrcode → 轮询 get_qrcode_status）
//  收信：HTTP 长轮询 getupdates
//  发信：HTTP sendmessage（文本）
//  暂不支持：媒体收发（需 AES-128-ECB + CDN）、typing、实名绑定
// =====================================================================
struct WeixinConfig {
    std::string bot_token;
    std::string ilink_bot_id;
    std::string baseurl = "https://ilinkai.weixin.qq.com";
    std::string ilink_user_id;
    std::string cdn = "https://novac2c.cdn.weixin.qq.com/c2c";
};

class WeixinBotChannel {
public:
    WeixinBotChannel() = default;
    ~WeixinBotChannel();

    // ── 媒体 / typing / 实名 / PIN ──
    bool send_media(const std::string& to_user_id, const std::string& file_path, int media_type,
                    const std::string& context_token, std::string& err);
    bool download_media(const std::string& full_url, const std::string& encrypt_query_param,
                        const std::string& aes_key_b64_or_hex, const std::string& save_path,
                        std::string& err);
    bool set_typing(const std::string& to_user_id, bool on);
    bool realname_auth_url(std::string& auth_url, std::string& ticket, std::string& err);
    int realname_query(const std::string& ticket);
    void submit_verify_code(const std::string& code);
    std::string media_json() const;   // 最近一条入站媒体信息
    // 凭证快照 / 用已保存的凭证恢复登录态
    WeixinConfig config_snapshot() const {
        std::lock_guard<std::mutex> l(mu_);
        return cfg_;
    }
    void restore(const WeixinConfig& c);
    bool login_begin();                     // 取二维码（返回是否成功）
    std::string qrcode_content() const;     // 二维码图片 URL/内容
    std::string login_state() const;        // wait / scaned / confirmed / expired ...
    bool logged_in() const { return logged_in_.load(); }
    void start_monitor();                   // 登录成功后启动长轮询收消息
    void stop();
    void logout();
    std::string status_json() const;
    bool send_text(const std::string& to_user_id, const std::string& text,
                   const std::string& context_token);
    void set_message_handler(std::function<void(const JsonVal&)> cb) { on_message_ = std::move(cb); }

    long long msg_count() const { return msg_count_.load(); }
    // 最近一条入站消息的 context_token（按 to_user 记录），发送时自动带上
    std::string context_for(const std::string& user_id) const;

private:
    bool http_json(const std::string& method, const std::string& url_tail,
                   const std::string& body, bool with_auth, std::string& resp,
                   int timeout_ms);
    void login_loop();
    void monitor_loop();
    std::string host_of() const;
    std::string path_of(const std::string& tail) const;

    mutable std::mutex mu_;
    WeixinConfig cfg_;
    std::string qrcode_;
    std::string qrcode_img_;
    std::string login_state_ = "idle";
    std::atomic<bool> logged_in_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> login_running_{false};
    std::thread login_th_;
    std::thread monitor_th_;
    std::string updates_buf_;
    std::atomic<long long> msg_count_{0};
    std::string verify_code_;
    std::string typing_ticket_;
    std::string last_media_;      // 最近一条入站媒体（JSON：类型/URL/密钥）
    std::map<std::string, std::string> ctx_tokens_;   // user_id -> context_token
    std::function<void(const JsonVal&)> on_message_;
};

// 多平台入站消息（QQ / 微信），供主界面按通道展示
struct ChannelMessage {
    std::string channel;      // "qqbot" / "weixin"
    std::string peer;         // group_openid / openid / from_user_id
    std::string sender;       // 发送者显示名
    std::string text;         // 文本内容
    std::string media_hint;   // 媒体占位说明，如 [图片]/[文件 xxx]
    std::string event;        // QQ 事件名（如 GROUP_AT_MESSAGE_CREATE）
    std::string ts;           // ISO 时间
    int item_type = 0;        // 0文本 2图片 3语音 4文件 5视频
};

struct BotConfig {
    std::string config_path;   // 实际加载的配置文件路径（/api/settings 会返回，前端展示）
    std::string app_key, app_secret, api_domain, ws_url;
    std::string yuanbao_id;
    // 多群监听：所有被监听群，第一个为默认目标群（发送/转发/查询的默认目标）
    std::vector<std::string> listen_groups;
    int heartbeat_interval = 10;
    bool msg_log_enabled = true;         // 消息记录开关
    bool recall_monitor_enabled = false; // 撤回监控开关

    // ← 多 Bot：BOTS 数组（每项含 APP_KEY/APP_SECRET/YUANBAO_ID/LISTEN_GROUPS）。
    //   顶层 APP_KEY/APP_SECRET 对应 Bot 0；BOTS[i] 对应 Bot i+1。
    QQBotConfig qqbot;          // QQ Bot 通道配置
    WeixinConfig weixin;        // 微信 ClawBot 凭证（持久化）
    std::vector<BotEntry> bots;

    bool load(const std::string& path);

    // 默认目标群：监听列表第一项（主群概念已移除，无监听群时返回空串）
    const std::string& default_target() const {
        static const std::string empty;
        return listen_groups.empty() ? empty : listen_groups.front();
    }

    // 是否监听指定群
    bool is_listening(const std::string& group) const {
        if (group.empty()) return false;
        for (auto& g : listen_groups) if (g == group) return true;
        return false;
    }
};

// ═══════════════════════════════════════════════
//  主服务器类
// ═══════════════════════════════════════════════
class YuanbaoServer {
public:
    YuanbaoServer();
    ~YuanbaoServer();

    bool load_config(const std::string& path);
    // 纯内嵌模式：不监听任何 HTTP 端口（QML 界面通过进程内桥直接调用 route_api）
    bool start_no_http();

    // ── 回复状态心跳（RUNNING/FINISH）：控制元宝"加载中/思考中"气泡 ──
    // 收到 @本bot 的群消息或私聊时点亮（RUNNING，每 2s 续发），
    // 回复发送完成后收起（FINISH）。
    void heartbeat_start(bool is_group, const std::string& group, const std::string& to);
    void heartbeat_start_chat(bool is_c2c, const std::string& group, const std::string& peer);
    void heartbeat_finish(bool is_group, const std::string& group, const std::string& to);
    void heartbeat_finish_chat(bool is_c2c, const std::string& group, const std::string& peer);
    void heartbeat_finish_all();                     // 退出前收尾所有活跃气泡
    int  heartbeat_cleanup_stale();                  // 连接就绪后清理上次进程残留

    // ── QQ Bot 通道（多平台支持）──
    bool qqbot_start();
    void qqbot_stop();
    bool qqbot_send(const std::string& target, const std::string& text, bool is_group);
    bool qqbot_send_media(const std::string& target, const std::string& media_url,
                          const std::string& file_path, int file_type, bool is_group,
                          std::string& err);
    bool qqbot_send_raw(const std::string& target, bool is_group,
                        const std::string& payload_json, std::string& err);
    std::string qqbot_status_json() const;
    QQBotChannel& qqbot_channel() { return qqbot_; }
    void register_channel_callbacks();
    // 多平台消息：会话列表 / 指定会话消息（供主界面通道切换）
    std::string channel_conversations_json(const std::string& channel) const;
    std::string channel_messages_json(const std::string& channel, const std::string& peer,
                                      int limit) const;
    void qqbot_configure(const std::string& app_id, const std::string& app_secret, bool enable);

    // ── 微信 ClawBot 通道 ──
    bool weixin_login_begin();
    void weixin_stop();
    void weixin_logout();
    bool weixin_send(const std::string& to_user_id, const std::string& text);
    std::string weixin_status_json() const;
    WeixinBotChannel& weixin_channel() { return weixin_; }
    std::string weixin_media_json() const;
    // 把通道内已登录的微信凭证同步进 config_ 并落盘（变化时才写）
    void sync_weixin_credentials();
    // ── 微信扩展能力 ──
    bool weixin_send_media(const std::string& to_user_id, const std::string& file_path,
                           int media_type, std::string& err);
    bool weixin_download_media(const std::string& full_url, const std::string& param,
                               const std::string& aes_key, const std::string& save_path,
                               std::string& err);
    bool weixin_typing(const std::string& to_user_id, bool on);
    bool weixin_realname_auth(std::string& auth_url, std::string& ticket, std::string& err);
    int  weixin_realname_query(const std::string& ticket);
    void weixin_submit_pin(const std::string& code);


    void stop();

    // API 路由（纯内嵌模式由 GUI 桥直接调用；返回 HttpResponse，含 body 与 Content-Type）
    HttpResponse route_api(const HttpRequest& req);


    // 刷屏
    std::string flood_start(const std::string& text, int count, int delay, int batch,
                            const std::string& mode, const std::string& group);
    void flood_cancel(const std::string& id);
    std::string flood_stats();
    void flood_set_sender(std::function<void(const std::string&, const std::string&)> cb) {
        flood_engine_.sender_ = std::move(cb);
    }

    // Bot 消息发送
    bool send_group_text(const std::string& group, const std::string& text);
    bool send_c2c_text(const std::string& to, const std::string& text);
    void record_sent_message(const std::string& group, const std::string& text);
    // ← 扩展：记录自己发送的消息（可携带 media_info，如贴纸），供前端实时显示
    void record_sent_message(const std::string& group, const std::string& text, const JsonVal& media_info);
    // ← 补：记录自己发送的带引用消息（quote = {sender_nickname, sender_id, msg_id, desc}）
    void record_sent_message(const std::string& group, const std::string& text, const JsonVal& media_info, const JsonVal& quote);
    // ← 补：按被引用消息 ID 从消息缓存构造引用信息（发送引用消息后记录用）
    JsonVal build_quote_from_cache(const std::string& ref_id);
    // ← 补：记录自己发送的私聊消息（带 peer，供前端按人过滤历史）
    void record_sent_c2c_message(const std::string& to, const std::string& text);
    // Bot 在群里的显示昵称（从成员缓存获取，找不到回退"元宝"）
    std::string bot_display_name();
    bool send_group_sticker(const std::string& group, const std::string& sticker_json,
                            const std::string& at_user = "", const std::string& at_nick = "",
                            const std::string& text = "");
    bool send_group_image(const std::string& group, const std::string& url,
                          const std::string& uuid = "", int size = 0, int w = 0, int h = 0,
                          const std::string& at_user = "", const std::string& at_nick = "");
    bool send_group_file(const std::string& group, const std::string& url,
                         const std::string& file_name = "",
                         const std::string& uuid = "", int file_size = 0,
                         const std::string& at_user = "", const std::string& at_nick = "");
    bool send_group_at(const std::string& group, const std::string& text,
                       const std::string& user_id, const std::string& display_name = "");
    bool send_group_multi_at(const std::string& group, const std::string& text,
                             const std::vector<std::pair<std::string, std::string>>& at_users);
    bool send_group_parts(const std::string& group, const std::vector<proto::SendPart>& parts);
    bool send_group_at_all(const std::string& group);
    bool send_group_reply(const std::string& group, const std::string& text, const std::string& ref_msg_id,
                          const std::string& at_user = "", const std::string& at_nick = "");
    // 文件上传：genUploadInfo → COS 上传，返回文件 URL（与 Python sender.py 一致）
    bool upload_media(const std::string& file_name, const std::string& file_data,
                      std::string& out_url, std::string& out_uuid);

    // 消息缓存
    static constexpr size_t MAX_MSG_CACHE = 500;
    std::vector<JsonVal> msg_cache_;
    std::mutex msg_mu_;
    void cache_message(const JsonVal& msg);

    // 群成员缓存（get_group_member_list 响应），按群号分别缓存
    struct MemberCacheEntry {
        std::vector<std::pair<std::string, std::string>> members; // {user_id, nick_name}
        std::string owner_id;
        std::string group_name;
        int64_t fetched_at = 0;
    };
    std::map<std::string, MemberCacheEntry> members_cache_map_;   // group_code -> 缓存
    std::string members_owner_id_;    // 当前查询群主（兼容旧引用）
    std::string members_group_name_;  // 当前查询群名（兼容旧引用）
    std::mutex members_mu_;
    std::mutex members_query_mu_;     // 串行化成员/群信息查询，避免并发覆盖响应标志
    std::condition_variable members_cv_;
    bool members_response_ = false;
    bool group_info_response_ = false;
    int64_t members_fetched_at_ = 0;  // 最近成功获取时间（ms），用于复用缓存避免轮询风暴
    std::string members_request_group_; // 最近一次成员查询的群号（get_group_member_list 响应写入缓存归属）
    // ← 图片代理：保存最近一次上传的 COS 临时凭证，用于重新签名 GET 下载 URL
    std::string cos_upload_region_, cos_upload_bucket_, cos_upload_location_;
    std::string cos_upload_secret_id_, cos_upload_secret_key_, cos_upload_token_;
    std::string cos_upload_key_time_;
    int64_t cos_upload_expired_ = 0;
    // 多群聊监听：PUSH/日志中发现的 bot 所在群（group_code -> group_name，空名待查询）
    std::map<std::string, std::string> known_groups_;
    bool groups_scanned_ = false;       // 是否已从持久文件/历史日志恢复过群列表
    void persist_known_groups();        // 群列表落盘（logs/known_groups.json）
    void load_known_groups();           // 从持久文件恢复群列表
    void auto_listen_from_known();      // 自动获取监听群：listen_groups 为空时全量同步所有已发现群

    // 在途 query_group_info 请求关联表（msg_id -> group_code）
    // 取代原先单槽位 pending_query_group_，并发查询响应按 msg_id 精确回写，杜绝群名张冠李戴
    std::map<std::string, std::string> pending_query_groups_;


    // Bot 连接
    bool bot_connect();
    void bot_disconnect();
    bool bot_is_connected() const { return bot_connected_.load(); }
    bool bot_sign_token();

    // ← 多 Bot：切换当前 Bot（断开旧连接 → 加载对应凭证 → 重连）。
    //   BOTS 数组包含全部 Bot（BOTS[0] 即第一组凭证）。
    //   返回是否成功；失败时保持旧 Bot 不变。
    bool switch_bot(int index);
    // 当前 Bot 序号（0 起）
    int current_bot_index() const { return current_bot_index_; }
    // Bot 总数（= BOTS 数组长度）
    int bot_count() const { return (int)config_.bots.size(); }
    // 获取某 Bot 的显示名（index 越界返回空）
    std::string bot_name(int index) const;
    // 当前 Bot 的显示名
    std::string current_bot_name() const;

    // 贴纸
    StickerLibrary stickers_;
    void handle_recall_notification(const JsonVal& push_json);  // 撤回事件通知（对齐 Python group_monitor.py）
    void save_config();

    // 转发模式
    bool forward_enabled_ = false;
    bool forward_at_only_ = false;
    bool forward_at_yuanbao_ = true;
    std::string wait_yuanbao_reply_ = "true";
    std::mutex forward_mu_;
    // 代理转发：等待元宝回复回传的 FIFO 队列（原群, 原消息 msg_id）
    std::deque<std::pair<std::string, std::string>> forward_queue_;

    // 心跳
    int heartbeat_interval_ = 10;
    std::atomic<int64_t> last_heartbeat_{0};

    // ← 性能优化：/api/messages 查询缓存（避免每次轮询重读日志文件）
    //   key = 群过滤 + c2c 过滤；total_written 变化时缓存失效
    struct MsgCacheEntry {
        uint64_t version = 0;        // 对应的 msg_logger_.total_written
        std::string body;            // 缓存的 JSON 响应
        size_t cache_size = 0;       // 缓存的消息条数
    };
    std::map<std::string, MsgCacheEntry> msg_cache_map_;
    std::mutex msg_cache_map_mu_;

private:
    BotConfig config_;
    std::atomic<bool> running_{false};
    flood::FloodEngine flood_engine_;
    MessageLogger msg_logger_{"./logs"};


    std::atomic<uint64_t> flood_total_sent_{0};

    // Bot WebSocket
    std::atomic<bool> bot_connected_{false};
    std::atomic<bool> bot_running_{false};
    std::atomic<bool> bot_connecting_{false};  // 连接进行中（异步连接标记）
    int current_bot_index_ = 0;   // 当前 Bot 序号（0 = 顶层凭证）
    std::atomic<bool> auth_response_received_{false};
    bool sync_sent_ = false;
    int bot_ws_fd_ = -1;
#ifndef YUANBAO_NO_OPENSSL
    SSL* bot_ws_ssl_ = nullptr;
    SSL_CTX* bot_ws_ssl_ctx_ = nullptr;
#endif
    // 连接线程是否已退出：joinable() 在线程结束后仍为 true，不能用它判断"跑完没有"
    std::atomic<bool> bot_ws_exited_{false};
    std::thread bot_ws_thread_;

    // ── 后台任务线程登记 ──
    // 原来这些任务用 std::thread(...).detach()：线程捕获 this，却可能活过服务器对象
    // （关闭时仍在重连/发送/等待 HTTP），造成 use-after-free。
    // 改为登记到下表，stop() 时统一 join；已完成的在下次 spawn 时回收，避免无限增长。
    struct BgTask {
        std::thread th;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::mutex bg_mu_;
    std::vector<BgTask> bg_tasks_;
    void spawn_bg(std::function<void()> fn);

    std::string client_token_;
    uint32_t bot_seq_no_ = 0;
    std::mutex bot_send_mu_;
    std::set<std::string> seen_msg_ids_;
    std::mutex seen_mu_;


    // Bot 内部方法
    bool bot_ws_connect();
    bool bot_ws_send_bytes(const Bytes& data);
    Bytes bot_ws_build_auth();
    Bytes bot_ws_build_ping();
    Bytes bot_ws_build_sync_info();
    Bytes bot_ws_build_send_group_msg(const std::string& text, const std::string& group);
    Bytes bot_ws_build_send_c2c_msg(const std::string& text, const std::string& to);
    Bytes bot_ws_build_sticker_msg(const std::string& sticker_json, const std::string& group,
                                   const std::string& at_user = "", const std::string& at_nick = "",
                                   const std::string& text = "");
    Bytes bot_ws_build_get_members_msg(const std::string& group);
    Bytes bot_ws_build_query_group_info_msg(const std::string& group, const std::string& msg_id);
    // ── 回复状态心跳内部实现 ──
    struct HBSession {
        bool is_group = true;
        std::string group;
        std::string to;
        uint64_t start_ms = 0;
        int64_t last_emit_ms = 0;
        std::atomic<bool> stop{false};
        bool need_finish = false;        // FINISH 未送达 → 连接恢复后补发
        uint64_t need_finish_since = 0;
    };
    std::map<std::string, std::shared_ptr<HBSession>> hb_sessions_;
    std::mutex hb_mu_;
    std::thread hb_thread_;
    std::atomic<bool> hb_thread_started_{false};
    QQBotChannel qqbot_;      // QQ Bot 通道
    WeixinBotChannel weixin_;   // 微信 ClawBot 通道
    // ── 多平台入站消息存储（QQ/微信）──
    std::vector<ChannelMessage> channel_msgs_;
    mutable std::mutex channel_msgs_mu_;
    void append_channel_message(const ChannelMessage& m);


    bool heartbeat_send(bool is_group, const std::string& group, const std::string& to,
                        int heartbeat, uint64_t send_time_ms);
    void heartbeat_loop();
    std::string hb_sessions_path() const;
    void hb_persist_locked();
    Bytes bot_ws_build_group_heartbeat(const std::string& group, const std::string& to,
                                       int heartbeat, uint64_t send_time_ms);
    Bytes bot_ws_build_private_heartbeat(const std::string& to, int heartbeat);

    void bot_ws_recv_loop();
    void bot_handle_frame(const Bytes& data);
};

#ifdef YUANBAO_IMPLEMENTATION

// =====================================================================
//  实现部分：仅在定义了 YUANBAO_IMPLEMENTATION 的翻译单元（main.cpp）中编译；
//  其他翻译单元（QtApi.cpp / AppRuntime.cpp）include 本文件时只获得上面的声明。
// =====================================================================

#include <regex>
#include <cstdlib>
#include <fstream>
#include <set>
#include <cstddef>
#include <cstdarg>
#include <cstdio>

// ── MinGW-w64 (UCRT) 静态链接 OpenSSL 兼容层 ──
// 问题：静态库 libcrypto.a 引用 MSVCRT 风格的导入符号 __imp__vsnprintf，
//       而 UCRT 版 MinGW-w64 不提供该导入 thunk，导致静态链接失败。
// 解决：手工定义 __imp__vsnprintf 为函数指针数据符号，转发到 vsnprintf。
#if defined(_WIN32) && defined(__MINGW32__)
extern "C" {
static int vsnprintf_shim(char* s, size_t n, const char* format, va_list ap) {
    return vsnprintf(s, n, format, ap);
}
// libcrypto.a 通过 __imp__vsnprintf 间接调用，此处提供函数指针数据符号
inline int (*__imp__vsnprintf)(char*, size_t, const char*, va_list) = vsnprintf_shim;
}
#endif

#ifndef YUANBAO_NO_OPENSSL
  #include <openssl/ssl.h>
  #include <openssl/err.h>
  #include <openssl/sha.h>
  #include <openssl/hmac.h>
#include <openssl/evp.h>
#endif

// =====================================================================
//  JSON 实现
// =====================================================================
inline std::string json_quote(const std::string& s) {
    std::ostringstream oss;
    oss << '"';
    for (char c : s) {
        if (c == '"') oss << "\\\"";
        else if (c == '\\') oss << "\\\\";
        else if (c == '\n') oss << "\\n";
        else if (c == '\r') oss << "\\r";
        else if (c == '\t') oss << "\\t";
        else if ((unsigned char)c >= 32) oss << c;
    }
    oss << '"';
    return oss.str();
}

static std::string json_val_str(const JsonVal& val) {
    if (!val.obj.empty()) {
        std::ostringstream o; o << '{'; bool f = true;
        for (auto& kv : val.obj) {
            if (!f) o << ',';
            f = false;
            o << json_quote(kv.first) << ':' << json_compact(kv.second);
        }
        o << '}'; return o.str();
    } else if (!val.arr.empty()) {
        std::ostringstream o; o << '['; bool f = true;
        for (auto& i : val.arr) {
            if (!f) o << ',';
            f = false;
            o << json_compact(i);
        }
        o << ']'; return o.str();
    }
    switch (val.v.index()) {
        case 1: return json_quote(std::get<1>(val.v));
        case 2: { std::ostringstream o; o << std::get<2>(val.v); return o.str(); }
        case 3: return std::get<3>(val.v) ? "true" : "false";
        default: return "null";
    }
}

inline std::string json_compact(const JsonVal& v) { return json_val_str(v); }

inline bool json_parse(const std::string& s, JsonVal& out) {
    size_t pos = 0;
    std::function<JsonVal()> parse_val;

    auto skip_ws = [&]() {
        while (pos < s.size() && std::isspace((unsigned char)s[pos])) pos++;
    };

    auto parse_str = [&]() -> std::string {
        if (pos >= s.size() || s[pos] != '"') return "";
        pos++;
        std::string r;
        while (pos < s.size() && s[pos] != '"') {
            if (s[pos] == '\\' && pos + 1 < s.size()) {
                pos++;
                switch (s[pos]) {
                    case 'n': r += '\n'; break;
                    case 'r': r += '\r'; break;
                    case 't': r += '\t'; break;
                    case '"': r += '"'; break;
                    case '\\': r += '\\'; break;
                    case '/': r += '/'; break;
                    case 'u': {
                        // ← 修复：支持 \uXXXX Unicode 转义。浏览器 JSON.stringify 会把
                        //   中文等非 ASCII 字符转义为 \uXXXX 形式（如 "害羞" → "\u5bb3\u7f9e"），
                        //   原实现未处理导致中文内容/贴纸名称解析成乱码而匹配失败。
                        //   这里按 UTF-16 代理对处理，完整支持基本平面 + 增补平面（emoji）。
                        if (pos + 4 < s.size()) {
                            auto hexval = [](char c) -> int {
                                if (c >= '0' && c <= '9') return c - '0';
                                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                                return -1;
                            };
                            int h1 = hexval(s[pos + 1]), h2 = hexval(s[pos + 2]);
                            int h3 = hexval(s[pos + 3]), h4 = hexval(s[pos + 4]);
                            if (h1 >= 0 && h2 >= 0 && h3 >= 0 && h4 >= 0) {
                                uint32_t cp = (uint32_t)((h1 << 12) | (h2 << 8) | (h3 << 4) | h4);
                                pos += 4;
                                // 处理代理对（emoji 等增补平面字符）
                                if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 < s.size()
                                    && s[pos + 1] == '\\' && s[pos + 2] == 'u') {
                                    int l1 = hexval(s[pos + 3]), l2 = hexval(s[pos + 4]);
                                    int l3 = hexval(s[pos + 5]), l4 = hexval(s[pos + 6]);
                                    if (l1 >= 0 && l2 >= 0 && l3 >= 0 && l4 >= 0) {
                                        uint32_t lo = (uint32_t)((l1 << 12) | (l2 << 8) | (l3 << 4) | l4);
                                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                            pos += 6;
                                        }
                                    }
                                }
                                // UTF-8 编码
                                if (cp < 0x80) {
                                    r += (char)cp;
                                } else if (cp < 0x800) {
                                    r += (char)(0xC0 | (cp >> 6));
                                    r += (char)(0x80 | (cp & 0x3F));
                                } else if (cp < 0x10000) {
                                    r += (char)(0xE0 | (cp >> 12));
                                    r += (char)(0x80 | ((cp >> 6) & 0x3F));
                                    r += (char)(0x80 | (cp & 0x3F));
                                } else {
                                    r += (char)(0xF0 | (cp >> 18));
                                    r += (char)(0x80 | ((cp >> 12) & 0x3F));
                                    r += (char)(0x80 | ((cp >> 6) & 0x3F));
                                    r += (char)(0x80 | (cp & 0x3F));
                                }
                            } else {
                                r += 'u';
                            }
                        } else {
                            r += 'u';
                        }
                        break;
                    }
                    default: r += s[pos]; break;
                }
            } else {
                r += s[pos];
            }
            pos++;
        }
        if (pos < s.size()) pos++;
        return r;
    };

    parse_val = [&]() -> JsonVal {
        skip_ws();
        if (pos >= s.size()) return JsonVal{};
        char c = s[pos];

        if (c == '{') {
            JsonVal v; pos++;
            skip_ws();
            if (pos < s.size() && s[pos] == '}') { pos++; return v; }
            while (pos < s.size()) {
                skip_ws();
                if (s[pos] == '}') { pos++; break; }
                std::string key = parse_str();
                skip_ws();
                if (pos < s.size() && s[pos] == ':') pos++;
                v.obj[key] = parse_val();
                skip_ws();
                if (pos < s.size() && s[pos] == ',') pos++;
            }
            return v;
        } else if (c == '[') {
            JsonVal v; pos++;
            skip_ws();
            if (pos < s.size() && s[pos] == ']') { pos++; return v; }
            while (pos < s.size()) {
                skip_ws();
                if (s[pos] == ']') { pos++; break; }
                v.arr.push_back(parse_val());
                skip_ws();
                if (pos < s.size() && s[pos] == ',') pos++;
            }
            return v;
        } else if (c == '"') {
            JsonVal v; v.v = parse_str(); return v;
        } else if (c == 't' && s.substr(pos, 4) == "true") {
            pos += 4; JsonVal v; v.v = true; return v;
        } else if (c == 'f' && s.substr(pos, 5) == "false") {
            pos += 5; JsonVal v; v.v = false; return v;
        } else if (c == 'n' && s.substr(pos, 4) == "null") {
            pos += 4; return JsonVal{};
        } else {
            size_t start = pos;
            while (pos < s.size() &&
                   (std::isdigit((unsigned char)s[pos]) || s[pos] == '.' ||
                    s[pos] == '-' || s[pos] == '+' || s[pos] == 'e' || s[pos] == 'E'))
                pos++;
            if (start < pos) {
                try {
                    JsonVal v; v.v = std::stod(s.substr(start, pos - start)); return v;
                } catch (...) {
                    // stod 异常（如 "1e"、损坏数字）：推进一位后继续，避免崩溃
                }
            }
            // 非法字符/损坏数字：强制推进，避免解析器无限循环（恶意/损坏 JSON 的健壮性）
            pos++;
        }
        return JsonVal{};
    };

    out = parse_val();
    return true;
}


// =====================================================================
//  消息日志实现
// =====================================================================
MessageLogger::MessageLogger(const std::string& dir) : base_dir(dir) {
#ifdef _WIN32
    _mkdir(base_dir.c_str());
#else
    mkdir(base_dir.c_str(), 0755);
#endif
    today_date_ = current_date();
    writer_ = std::thread([this]() { write_loop(); });
}
MessageLogger::~MessageLogger() { stop(); }

std::string MessageLogger::current_date() {
    time_t t = time(nullptr);
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[32];
    strftime(buf, sizeof(buf), "%Y%m%d", &tm_buf);
    return std::string(buf);
}

void MessageLogger::log(const JsonVal& msg) { if (!enabled.load()) return; log_raw(json_compact(msg)); }
void MessageLogger::log_raw(const std::string& line) {
    if (!enabled.load()) return;
    std::lock_guard<std::mutex> l(mu_);
    queue_.push_back(line);
}
void MessageLogger::stop() {
    running_ = false;
    if (writer_.joinable()) writer_.join();
}

void MessageLogger::clear_all() {
    // 1) 清空待写队列，避免残留历史消息被 flush 重新写回
    {
        std::lock_guard<std::mutex> l(mu_);
        queue_.clear();
    }
    // 2) 删除所有已写入的日志文件（jsonl + txt）
    DIR* d = opendir(base_dir.c_str());
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d))) {
        std::string n = ent->d_name;
        bool is_msg_log = (n.rfind("messages_", 0) == 0 && n.size() > 4 &&
                           (n.compare(n.size() - 4, 4, ".log") == 0 ||
                            n.compare(n.size() - 4, 4, ".txt") == 0));
        if (is_msg_log) std::remove((base_dir + "/" + n).c_str());
    }
    closedir(d);
}

void MessageLogger::write_loop() {
    try {
    std::vector<std::string> buf;
    int64_t last_flush = 0;
    while (running_) {
        {
            std::lock_guard<std::mutex> l(mu_);
            while (!queue_.empty()) {
                buf.push_back(std::move(queue_.front()));
                queue_.pop_front();
            }
        }
        if (buf.size() >= 10 || (!buf.empty() && util::now_ms() - last_flush > 2000)) {
            flush(buf);
            buf.clear();
            last_flush = util::now_ms();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    flush(buf);
    } catch (const std::exception& e) {
        std::cerr << "[Logger] write_loop 异常: " << e.what() << "\n";
    } catch (...) {
        std::cerr << "[Logger] write_loop 未知异常\n";
    }
}

void MessageLogger::flush(const std::vector<std::string>& buf) {
    if (buf.empty()) return;
    std::string date = current_date();
    if (date != today_date_) today_date_ = date;

    std::string jsonl_path = base_dir + "/messages_" + today_date_ + ".log";
    std::string txt_path = base_dir + "/messages_" + today_date_ + ".txt";

    FILE* fj = fopen(jsonl_path.c_str(), "a");
    FILE* ft = fopen(txt_path.c_str(), "a");
    if (fj && ft) {
        for (auto& line : buf) {
            fprintf(fj, "%s\n", line.c_str());
            JsonVal v;
            if (json_parse(line, v)) {
                std::string ts = v["timestamp"].asString();
                std::string gc = v["group_code"].asString();
                std::string name = v["sender_name"].asString();
                std::string uid = v["sender_id"].asString();
                std::string content = v["content"].asString();
                std::string media_tag;
                if (v["media_type"].asString() == "image") media_tag = " [图片]";
                else if (v["media_type"].asString() == "sticker") media_tag = " [贴纸]";
                fprintf(ft, "[%s] [群:%s] %s(%s): %s%s\n",
                        ts.c_str(), gc.c_str(), name.c_str(), uid.c_str(),
                        content.c_str(), media_tag.c_str());
            }
        }
        fflush(fj); fclose(fj);
        fflush(ft); fclose(ft);
        total_written += buf.size();
    }
}

size_t MessageLogger::pending_count() const {
    std::lock_guard<std::mutex> l(mu_);
    return queue_.size();
}

static int64_t msglog_file_size(const std::string& path) {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &fad))
        return ((int64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    return 0;
#else
    struct stat st;
    if (stat(path.c_str(), &st) == 0) return (int64_t)st.st_size;
    return 0;
#endif
}

int64_t MessageLogger::today_jsonl_size() const {
    return msglog_file_size(base_dir + "/messages_" + today_date_ + ".log");
}

int64_t MessageLogger::today_txt_size() const {
    return msglog_file_size(base_dir + "/messages_" + today_date_ + ".txt");
}

int64_t MessageLogger::total_size() const {
    int64_t total = 0;
#ifdef _WIN32
    WIN32_FIND_DATAA ffd;
    std::string pattern = base_dir + "/*";
    HANDLE h = FindFirstFileA(pattern.c_str(), &ffd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                total += ((int64_t)ffd.nFileSizeHigh << 32) | ffd.nFileSizeLow;
        } while (FindNextFileA(h, &ffd));
        FindClose(h);
    }
#else
    DIR* d = opendir(base_dir.c_str());
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d))) {
            std::string n = ent->d_name;
            if (n == "." || n == "..") continue;
            total += msglog_file_size(base_dir + "/" + n);
        }
        closedir(d);
    }
#endif
    return total;
}

// =====================================================================
//  刷屏引擎实现
// =====================================================================
namespace flood {

static std::string to_fullwidth(const std::string& s) {
    std::string r;
    for (char c : s)
        r += (c >= '!' && c <= '~') ? (char)((unsigned char)c + 0xFEE0) : c;
    return r;
}

static std::string to_mock(const std::string& s) {
    static std::random_device rd;
    static std::mt19937 gen(rd());
    std::bernoulli_distribution d(0.5);
    std::string r;
    for (char c : s) {
        if (std::isalpha((unsigned char)c))
            r += d(gen) ? (char)std::toupper((unsigned char)c) : (char)std::tolower((unsigned char)c);
        else r += c;
    }
    return r;
}

static std::string to_zalgo(const std::string& s) {
    static const char16_t ups[] = {0x030D,0x030E,0x0304,0x0305,0x0311,0x0306,0x0310,0x0352,0x0357,0x0307,0x0308,0x030A};
    static const char16_t dns[] = {0x0316,0x0317,0x0318,0x0319,0x031C,0x031D,0x031E,0x031F,0x0320,0x0324,0x0325,0x0329};
    static std::random_device rd; static std::mt19937 gen(rd());
    std::uniform_int_distribution<> ud(0, 11), dd(0, 5);
    std::u16string r;
    for (char ch : s) {
        char16_t c = (unsigned char)ch;
        r += c;
        for (int i = 0; i < ud(gen); i++) r += ups[gen() % 12];
        for (int i = 0; i < dd(gen); i++) r += dns[gen() % 12];
    }
    return std::string(r.begin(), r.end());
}

static std::string to_repeat(const std::string& s) {
    static std::random_device rd; static std::mt19937 gen(rd());
    std::uniform_int_distribution<> d(2, 5);
    std::string r;
    for (char c : s) for (int i = 0; i < d(gen); i++) r += c;
    return r;
}

static std::string to_alternate(const std::string& s) {
    std::string r; bool up = true;
    for (char c : s) {
        if (std::isalpha((unsigned char)c)) {
            r += up ? (char)std::toupper((unsigned char)c) : (char)std::tolower((unsigned char)c);
            up = !up;
        } else r += c;
    }
    return r;
}

static std::string to_emojify(const std::string& s) {
    static const char* faces[] = {"\xF0\x9F\x98\x80","\xF0\x9F\x98\x82","\xF0\x9F\x94\xA5","\xF0\x9F\x92\xAF","\xE2\x9C\xA8","\xE2\x9A\xA1","\xF0\x9F\x9A\x80","\xF0\x9F\x8E\x89","\xF0\x9F\x92\xA5","\xF0\x9F\x8C\x9F"};
    static const char* mid[]   = {"\xE2\xAD\x90","\xF0\x9F\x8C\x99","\xF0\x9F\x8C\x9E","\xF0\x9F\x8C\x88","\xF0\x9F\x8D\x80","\xF0\x9F\x8E\xB5","\xE2\x9A\xBD","\xF0\x9F\xA6\x8B"};
    static std::random_device rd; static std::mt19937 gen(rd());
    std::uniform_int_distribution<> fd(0, 9), md(0, 7);
    std::string r = std::string(faces[fd(gen)]) + " ";
    for (char c : s) { r += c; if (std::isalnum((unsigned char)c)) r += mid[md(gen)]; }
    r += " " + std::string(faces[fd(gen)]);
    return r;
}

static std::string to_ghost(const std::string& s) {
    static const char16_t ghost[] = {0x200B,0x200C,0x200D,0x2060,0x202F,0x205F};
    static std::random_device rd; static std::mt19937 gen(rd());
    std::u16string r;
    for (char ch : s) {
        r += (unsigned char)ch;
        if (std::isalnum((unsigned char)ch))
            for (size_t i = 0; i < (size_t)(gen() % 4); i++)
                r += ghost[gen() % 6];
    }
    return std::string(r.begin(), r.end());
}

static std::string to_matrix(const std::string& s) {
    static const char* nums = "0123456789";
    static std::random_device rd; static std::mt19937 gen(rd());
    std::uniform_int_distribution<> d(0, 9);
    std::string r;
    r += nums[d(gen)]; r += nums[d(gen)]; r += " ";
    for (char c : s) { r += c; r += nums[d(gen)]; }
    r += " " + std::string(1, nums[d(gen)]);
    return r;
}

inline std::string transform_text(const std::string& text, FloodMode mode) {
    switch (mode) {
        case FloodMode::FULLWIDTH: return to_fullwidth(text);
        case FloodMode::MOCK:      return to_mock(text);
        case FloodMode::ZALGO:     return to_zalgo(text);
        case FloodMode::REPEAT:    return to_repeat(text);
        case FloodMode::ALTERNATE: return to_alternate(text);
        case FloodMode::EMOJI:     return to_emojify(text);
        case FloodMode::GHOST:     return to_ghost(text);
        case FloodMode::MATRIX:    return to_matrix(text);
        default:                   return text;
    }
}

std::string FloodEngine::create_task(const FloodTask& task) {
    std::string id = util::random_id(12);
    auto t = std::make_shared<FloodTask>(task);
    t->created_at = util::now_ms();
    t->running = true;
    { std::lock_guard<std::mutex> l(mu_); tasks_[id] = t; stats_.total_tasks++; }

    active_threads_++;
    std::thread([this, id, t]() {
        // RAII 计数：无论正常结束还是抛异常，都要递减，shutdown() 才能正确等待
        struct Guard { FloodEngine* e; ~Guard() { e->active_threads_--; } } guard{this};
        std::random_device rd; std::mt19937 gen(rd());
        std::uniform_int_distribution<> delay_jitter(0, 20);
        for (int i = 0; i < t->count && !t->cancelled; i++) {
            std::string out_text = flood::transform_text(t->text, t->mode);
            if (sender_) sender_(t->group_code, out_text);
            t->sent++; total_sent_++;
            int jitter = delay_jitter(gen);
            // 分片睡眠：取消/退出时立即结束，不必等完整个间隔（否则关闭要卡住数十秒）
            int remain = t->delay_ms + jitter;
            while (remain > 0 && !t->cancelled) {
                int step = remain > 50 ? 50 : remain;
                std::this_thread::sleep_for(std::chrono::milliseconds(step));
                remain -= step;
            }
        }
        t->running = false;
        { std::lock_guard<std::mutex> l2(mu_); tasks_.erase(id); }
    }).detach();
    return id;
}

void FloodEngine::cancel_task(const std::string& id) {
    std::lock_guard<std::mutex> l(mu_);
    auto it = tasks_.find(id);
    if (it != tasks_.end()) it->second->cancelled = true;
}

// 关闭：取消所有任务并等待 detach 线程退出。
// 不等待的话，线程会在 FloodEngine（及其 sender_ 捕获的服务器对象）析构后继续访问 → 崩溃。
void FloodEngine::shutdown() {
    {
        std::lock_guard<std::mutex> l(mu_);
        for (auto& kv : tasks_) kv.second->cancelled = true;
    }
    for (int i = 0; i < 200 && active_threads_.load() > 0; i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));   // 上限 4s
}

std::string FloodEngine::get_task_status(const std::string& id) {
    std::lock_guard<std::mutex> l(mu_);
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return "{}";
    auto& t = it->second;
    std::ostringstream o;
    o << "{\"sent\":" << t->sent.load()
      << ",\"cancelled\":" << (t->cancelled.load() ? "true" : "false")
      << ",\"running\":" << (t->running.load() ? "true" : "false") << "}";
    return o.str();
}

std::string FloodEngine::list_tasks() {
    std::lock_guard<std::mutex> l(mu_);
    std::ostringstream o; o << "[";
    bool first = true;
    for (auto& kv : tasks_) {
        if (!first) o << ",";
        first = false;
        o << "{\"id\":\"" << kv.first << "\",\"sent\":" << kv.second->sent.load() << "}";
    }
    o << "]"; return o.str();
}

FloodStats FloodEngine::get_stats() const {
    std::lock_guard<std::mutex> l(mu_);
    FloodStats s;
    s.total_tasks = stats_.total_tasks;
    s.total_sent = total_sent_.load();
    s.active_tasks = 0;
    for (auto& kv : tasks_) { if (kv.second->running.load()) s.active_tasks++; }
    return s;
}

} // namespace flood

// =====================================================================
//  贴纸库实现
// =====================================================================
StickerLibrary::StickerLibrary() {
    std::vector<std::pair<std::string, std::string>> data = {
        {"六六六","278"},{"我想开了","262"},{"害羞","130"},{"比心","252"},
        {"委屈","125"},{"亲亲","146"},{"酷","131"},{"睡","145"},
        {"发呆","152"},{"可怜","157"},{"摊手","200"},{"头大","213"},
        {"吓","256"},{"吐血","203"},{"哼","185"},{"嘿嘿","220"},
        {"头秃","218"},{"暗中观察","221"},{"我酸了","224"},{"打call","246"},
        {"庆祝","251"},{"奋斗","151"},{"惊讶","143"},{"疑问","144"},
        {"仔细分析","248"},{"撅嘴","184"},{"泪奔","199"},{"尊嘟假嘟","276"},
        {"略略略","113"},{"困","180"},{"折磨","181"},{"抠鼻","182"},
        {"鼓掌","183"},{"斜眼笑","204"},{"辣眼睛","216"},{"哦哟","217"},
        {"吃瓜","222"},{"狗头","225"},{"敬礼","227"},{"哦","231"},
        {"拿到红包","236"},{"牛吖","239"},{"贴贴","272"},{"爱心","138"},
        {"晚安","170"},{"太阳","176"},{"柠檬","266"},{"大冤种","267"},
        {"吐了","132"},{"怒","134"},{"玫瑰","165"},{"凋谢","119"},
        {"点赞","159"},{"握手","164"},{"抱拳","163"},{"ok","169"},
        {"拳头","174"},{"鞭炮","191"},{"烟花","258"},
    };
    for (auto& kv : data) stickers[kv.first] = kv.second;
}

std::string StickerLibrary::find_by_name(const std::string& name) const {
    auto it = stickers.find(name);
    if (it != stickers.end()) return it->second;
    for (auto& kv : stickers) {
        if (kv.first.find(name) != std::string::npos) return kv.second;
    }
    return "";
}

// ← 补：扫描 ico 目录，建立 贴纸名称 → ico 文件名 映射。
//   文件名格式 "数字_名称.ico"（如 "01_六六六.ico"），去掉"数字_"前缀后与贴纸库名称匹配。
void StickerLibrary::scan_icons(const std::string& dir) {
    icons.clear();
    auto strip_prefix = [](std::string base) -> std::string {
        size_t us = base.find('_');
        if (us != std::string::npos) {
            std::string num = base.substr(0, us);
            bool all_digit = !num.empty() && std::all_of(num.begin(), num.end(),
                                                         [](char c) { return c >= '0' && c <= '9'; });
            if (all_digit) return base.substr(us + 1);
        }
        return base;
    };
#ifdef YUANBAO_PLATFORM_WINDOWS
    std::wstring pattern = util::utf8_to_wide(dir) + L"\\*.ico";
    WIN32_FIND_DATAW ffd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &ffd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::string fname = util::wide_to_utf8(std::wstring(ffd.cFileName));
        if (fname.size() < 5) continue;
        std::string base = fname.substr(0, fname.size() - 4);  // 去掉 ".ico"
        base = strip_prefix(base);
        if (!base.empty() && stickers.find(base) != stickers.end()) icons[base] = fname;
    } while (FindNextFileW(h, &ffd));
    FindClose(h);
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d))) {
        std::string n = ent->d_name;
        if (n.size() < 5 || n.compare(n.size() - 4, 4, ".ico") != 0) continue;
        std::string base = n.substr(0, n.size() - 4);
        base = strip_prefix(base);
        if (!base.empty() && stickers.find(base) != stickers.end()) icons[base] = n;
    }
    closedir(d);
#endif
}

std::string StickerLibrary::icon_file(const std::string& name) const {
    auto it = icons.find(name);
    return it != icons.end() ? it->second : "";
}

// =====================================================================
//  BotConfig 实现
// =====================================================================
bool BotConfig::load(const std::string& path) {
    config_path = path;
    std::ifstream f(path);
    if (!f.is_open()) return false;
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    auto gs = [&](const std::string& k) -> std::string {
        size_t p = content.find("\"" + k + "\"");
        if (p == std::string::npos) return "";
        size_t c = content.find(":", p);
        if (c == std::string::npos) return "";
        size_t q = content.find("\"", c);
        if (q == std::string::npos) return "";
        size_t qe = content.find("\"", q + 1);
        if (qe == std::string::npos) return "";
        return content.substr(q + 1, qe - q - 1);
    };

    auto gi = [&](const std::string& k, int def) -> int {
        size_t p = content.find("\"" + k + "\"");
        if (p == std::string::npos) return def;
        size_t c = content.find(":", p);
        if (c == std::string::npos) return def;
        size_t end = c + 1;
        while (end < content.size() && (content[end] == ' ' || content[end] == '\t')) end++;
        size_t start = end;
        while (end < content.size() && content[end] >= '0' && content[end] <= '9') end++;
        if (end > start) return util::safe_stoi(content.substr(start, end - start), def);
        return def;
    };

    auto gb = [&](const std::string& k, bool def) -> bool {
        size_t p = content.find("\"" + k + "\"");
        if (p == std::string::npos) return def;
        size_t c = content.find(":", p);
        if (c == std::string::npos) return def;
        // "false" 不包含子串 "true"，直接找 "true" 即可
        return content.find("true", c) != std::string::npos;
    };

    app_key = gs("APP_KEY");
    app_secret = gs("APP_SECRET");
    api_domain = gs("API_DOMAIN");
    ws_url = gs("WS_URL");
    yuanbao_id = gs("YUANBAO_ID");
    heartbeat_interval = gi("HEARTBEAT_INTERVAL", 10);

    // 多群监听列表：解析 JSON 数组 ["群1","群2"]（容错：直接写逗号分隔也行）
    listen_groups.clear();
    {
        size_t p = content.find("\"LISTEN_GROUPS\"");
        if (p != std::string::npos) {
            size_t c = content.find(":", p);
            size_t b = (c != std::string::npos) ? content.find('[', c) : std::string::npos;
            size_t e = (b != std::string::npos) ? content.find(']', b) : std::string::npos;
            if (b != std::string::npos && e != std::string::npos) {
                std::string arr = content.substr(b + 1, e - b - 1);
                size_t i = 0;
                while ((i = arr.find('"', i)) != std::string::npos) {
                    size_t q = arr.find('"', i + 1);
                    if (q == std::string::npos) break;
                    std::string g = arr.substr(i + 1, q - i - 1);
                    if (!g.empty()) listen_groups.push_back(g);
                    i = q + 1;
                }
            }
        }
    }

    // ← 多 Bot：解析 BOTS 数组（每项含 APP_KEY/APP_SECRET/YUANBAO_ID/LISTEN_GROUPS/NAME）
    bots.clear();
    {
        size_t p = content.find("\"BOTS\"");
        if (p != std::string::npos) {
            size_t c = content.find(":", p);
            size_t b = (c != std::string::npos) ? content.find('[', c) : std::string::npos;
            size_t e = (b != std::string::npos) ? content.rfind(']', c + 1000000) : std::string::npos;
            if (b != std::string::npos && e != std::string::npos && e > b) {
                std::string arr = content.substr(b + 1, e - b - 1);
                // 按对象切分（简单实现：按 "{" 到匹配的 "}"）
                size_t i = 0;
                while (i < arr.size()) {
                    size_t ob = arr.find('{', i);
                    if (ob == std::string::npos) break;
                    // 找该对象的结束 }（不考虑嵌套，BOTS 项内无嵌套对象）
                    size_t oe = arr.find('}', ob);
                    if (oe == std::string::npos) break;
                    std::string obj = arr.substr(ob, oe - ob + 1);
                    BotEntry be;
                    auto get_field = [&](const std::string& key) -> std::string {
                        size_t kp = obj.find("\"" + key + "\"");
                        if (kp == std::string::npos) return "";
                        size_t kc = obj.find(":", kp);
                        if (kc == std::string::npos) return "";
                        size_t kq = obj.find("\"", kc);
                        if (kq == std::string::npos) return "";
                        size_t kqe = obj.find("\"", kq + 1);
                        if (kqe == std::string::npos) return "";
                        return obj.substr(kq + 1, kqe - kq - 1);
                    };
                    be.name = get_field("NAME");
                    be.app_key = get_field("APP_KEY");
                    be.app_secret = get_field("APP_SECRET");
                    be.yuanbao_id = get_field("YUANBAO_ID");
                    // LISTEN_GROUPS（同顶层逻辑）
                    {
                        size_t lp = obj.find("\"LISTEN_GROUPS\"");
                        if (lp != std::string::npos) {
                            size_t lc = obj.find(":", lp);
                            size_t lb = (lc != std::string::npos) ? obj.find('[', lc) : std::string::npos;
                            size_t le = (lb != std::string::npos) ? obj.find(']', lb) : std::string::npos;
                            if (lb != std::string::npos && le != std::string::npos) {
                                std::string larr = obj.substr(lb + 1, le - lb - 1);
                                size_t li = 0;
                                while ((li = larr.find('"', li)) != std::string::npos) {
                                    size_t lq = larr.find('"', li + 1);
                                    if (lq == std::string::npos) break;
                                    std::string g = larr.substr(li + 1, lq - li - 1);
                                    if (!g.empty()) be.listen_groups.push_back(g);
                                    li = lq + 1;
                                }
                            }
                        }
                    }
                    if (!be.app_key.empty() && !be.app_secret.empty())
                        bots.push_back(be);
                    i = oe + 1;
                }
            }
        }
        // ← 修复：BOTS 数组统一管理所有 Bot（包含第一组凭证）。
        //   BOTS 为空时用顶层凭证兜底为 BOTS[0]（向后兼容旧配置）。
        if (bots.empty() && !app_key.empty() && !app_secret.empty()) {
            BotEntry be;
            be.name = "Bot 1";
            be.app_key = app_key;
            be.app_secret = app_secret;
            be.yuanbao_id = yuanbao_id;
            be.listen_groups = listen_groups;
            bots.push_back(be);
        }
        // ← 修复：删除顶层凭证后，用 BOTS[0] 填充顶层字段（当前 Bot 凭证存储），
        //   保证运行时 config_.app_key/app_secret 始终可用。
        if (!bots.empty()) {
            if (app_key.empty())     app_key = bots[0].app_key;
            if (app_secret.empty())  app_secret = bots[0].app_secret;
            if (yuanbao_id.empty())  yuanbao_id = bots[0].yuanbao_id;
            if (listen_groups.empty()) listen_groups = bots[0].listen_groups;
        }
    }


    msg_log_enabled = gb("MSG_LOG_ENABLED", true);
    // ── 多平台通道凭证（扁平键，避免依赖嵌套 JSON 解析）──
    qqbot.enabled = gb("QQBOT_ENABLED", false);
    qqbot.app_id = gs("QQBOT_APP_ID");
    qqbot.app_secret = gs("QQBOT_APP_SECRET");
    weixin.bot_token = gs("WEIXIN_BOT_TOKEN");
    weixin.ilink_bot_id = gs("WEIXIN_BOT_ID");
    weixin.ilink_user_id = gs("WEIXIN_USER_ID");
    {
        std::string bu = gs("WEIXIN_BASEURL");
        if (!bu.empty()) weixin.baseurl = bu;
    }
    recall_monitor_enabled = gb("RECALL_MONITOR_ENABLED", false);

    // 校验：顶层或 BOTS 至少有一个有效凭证
    if (!app_key.empty() && !app_secret.empty()) return true;
    for (auto& be : bots) {
        if (!be.app_key.empty() && !be.app_secret.empty()) return true;
    }
    return false;
}

// =====================================================================
//  HTTPS POST 客户端
// =====================================================================
#ifndef YUANBAO_NO_OPENSSL
static int https_post(const std::string& host, int port, const std::string& path,
                      const std::string& body,
                      const std::map<std::string, std::string>& extra_headers,
                      std::string& response_body, int timeout_ms = 10000) {
    int sock = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return -1;
    yb_platform::set_recv_timeout(sock, timeout_ms);
    yb_platform::set_send_timeout(sock, timeout_ms);

    struct hostent* he = gethostbyname(host.c_str());
    if (!he) { close_socket(sock); return -2; }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    memcpy(&addr.sin_addr, he->h_addr, (size_t)he->h_length);

    if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close_socket(sock); return -3;
    }

    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) { close_socket(sock); return -4; }
    SSL* ssl = SSL_new(ctx);
    if (!ssl) { SSL_CTX_free(ctx); close_socket(sock); return -5; }
    SSL_set_fd(ssl, sock);
    if (SSL_connect(ssl) != 1) {
        SSL_free(ssl); SSL_CTX_free(ctx); close_socket(sock); return -6;
    }

    std::ostringstream req;
    req << "POST " << path << " HTTP/1.1\r\n"
        << "Host: " << host << ":" << port << "\r\n"
        << "Content-Type: application/json; charset=utf-8\r\n"
        << "X-Source: YB\r\n"
        << "Content-Length: " << body.size() << "\r\n";
    for (auto& kv : extra_headers)
        req << kv.first << ": " << kv.second << "\r\n";
    req << "Connection: close\r\n\r\n" << body;

    std::string req_str = req.str();
    if (SSL_write(ssl, req_str.data(), (int)req_str.size()) < 0) {
        SSL_free(ssl); SSL_CTX_free(ctx); close_socket(sock); return -7;
    }

    std::string raw;
    char buf[8192];
    int n;
    while ((n = SSL_read(ssl, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0'; raw += buf;
    }
    SSL_shutdown(ssl); SSL_free(ssl); SSL_CTX_free(ctx); close_socket(sock);

    size_t header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos) return -8;

    std::string headers = raw.substr(0, header_end);
    std::string body_part = raw.substr(header_end + 4);

    bool chunked = false;
    {
        std::istringstream hs(headers);
        std::string line;
        while (std::getline(hs, line)) {
            std::transform(line.begin(), line.end(), line.begin(), ::tolower);
            if (line.find("transfer-encoding") != std::string::npos &&
                line.find("chunked") != std::string::npos) { chunked = true; break; }
        }
    }

    if (chunked) {
        std::string decoded;
        size_t pos = 0;
        while (pos < body_part.size()) {
            size_t crlf = body_part.find("\r\n", pos);
            if (crlf == std::string::npos) break;
            std::string len_str = body_part.substr(pos, crlf - pos);
            int chunk_len = (int)std::stoul(len_str, nullptr, 16);
            if (chunk_len == 0) break;
            decoded += body_part.substr(crlf + 2, (size_t)chunk_len);
            pos = crlf + 2 + (size_t)chunk_len;
        }
        response_body = decoded;
    } else {
        response_body = body_part;
    }
    return 0;
}

/** 通用 HTTPS 请求（支持 PUT/二进制 body，用于 COS 上传） */
static int https_request(const std::string& method, const std::string& host, int port,
                         const std::string& path, const std::string& body,
                         const std::string& content_type,
                         const std::map<std::string, std::string>& extra_headers,
                         std::string& response_body, int timeout_ms = 30000) {
    int sock = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return -1;
    yb_platform::set_recv_timeout(sock, timeout_ms);
    yb_platform::set_send_timeout(sock, timeout_ms);

    struct hostent* he = gethostbyname(host.c_str());
    if (!he) { close_socket(sock); return -2; }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    memcpy(&addr.sin_addr, he->h_addr, (size_t)he->h_length);

    if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close_socket(sock); return -3;
    }

    SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) { close_socket(sock); return -4; }
    SSL* ssl = SSL_new(ctx);
    if (!ssl) { SSL_CTX_free(ctx); close_socket(sock); return -5; }
    SSL_set_fd(ssl, sock);
    if (SSL_connect(ssl) != 1) {
        SSL_free(ssl); SSL_CTX_free(ctx); close_socket(sock); return -6;
    }

    std::ostringstream req;
    req << method << " " << path << " HTTP/1.1\r\n"
        << "Host: " << host << "\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n";
    for (auto& kv : extra_headers)
        req << kv.first << ": " << kv.second << "\r\n";
    req << "Connection: close\r\n\r\n";
    std::string req_str = req.str();
    req_str += body;  // 二进制安全拼接

    size_t sent_total = 0;
    while (sent_total < req_str.size()) {
        int w = SSL_write(ssl, req_str.data() + sent_total, (int)(req_str.size() - sent_total));
        if (w <= 0) { SSL_free(ssl); SSL_CTX_free(ctx); close_socket(sock); return -7; }
        sent_total += (size_t)w;
    }

    std::string raw;
    char buf[16384];
    int n;
    while ((n = SSL_read(ssl, buf, sizeof(buf))) > 0)
        raw.append(buf, (size_t)n);
    SSL_shutdown(ssl); SSL_free(ssl); SSL_CTX_free(ctx); close_socket(sock);

    size_t header_end = raw.find("\r\n\r\n");
    if (header_end == std::string::npos) return -8;
    std::string headers = raw.substr(0, header_end);
    std::string body_part = raw.substr(header_end + 4);

    bool chunked = false;
    bool has_cl = false;
    size_t cl = 0;
    {
        std::istringstream hs(headers);
        std::string line;
        while (std::getline(hs, line)) {
            std::string low = line;
            std::transform(low.begin(), low.end(), low.begin(), ::tolower);
            if (low.find("transfer-encoding") != std::string::npos &&
                low.find("chunked") != std::string::npos) chunked = true;
            if (low.find("content-length") != std::string::npos) {
                has_cl = true;
                size_t colon = low.find(':');
                if (colon != std::string::npos)
                    cl = (size_t)std::stoll(low.substr(colon + 1));
            }
        }
    }

    if (chunked) {
        std::string decoded;
        size_t pos = 0;
        while (pos < body_part.size()) {
            size_t crlf = body_part.find("\r\n", pos);
            if (crlf == std::string::npos) break;
            std::string len_str = body_part.substr(pos, crlf - pos);
            int chunk_len = (int)std::stoul(len_str, nullptr, 16);
            if (chunk_len == 0) break;
            decoded += body_part.substr(crlf + 2, (size_t)chunk_len);
            pos = crlf + 2 + (size_t)chunk_len;
        }
        response_body = decoded;
    } else if (has_cl && body_part.size() > cl) {
        response_body = body_part.substr(0, cl);
    } else {
        response_body = body_part;
    }
    return 0;
}
#endif

// =====================================================================
//  Bot 鉴权
// =====================================================================
bool YuanbaoServer::bot_sign_token() {
    // 与 Python 一致：如果已有 token，直接复用，不重复签票
    if (!client_token_.empty() && !config_.yuanbao_id.empty()) return true;
    if (config_.app_key.empty() || config_.app_secret.empty()) return false;

    // 生成 UTC+8 时间戳（系统已经是 Asia/Shanghai 时区）
    time_t t = time(nullptr);
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif

    char time_buf[64];
    strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%S+08:00", &tm_buf);
    std::string timestamp = time_buf;

    std::string nonce = util::random_hex_id();

    // 签名: HMAC-SHA256(key=APP_SECRET, data=nonce+timestamp+APP_KEY+APP_SECRET)
    std::string plain = nonce + timestamp + config_.app_key + config_.app_secret;
    std::string signature;

#ifndef YUANBAO_NO_OPENSSL
    {
        unsigned char result[EVP_MAX_MD_SIZE];
        unsigned int result_len = 0;
        HMAC(EVP_sha256(),
             config_.app_secret.data(), (int)config_.app_secret.size(),
             (const unsigned char*)plain.data(), plain.size(),
             result, &result_len);
        char hex[65];
        for (unsigned int i = 0; i < result_len; i++)
            sprintf(hex + i * 2, "%02x", result[i]);
        signature = std::string(hex, result_len * 2);
    }
#else
    signature = sha1_hex(plain);
#endif

    std::ostringstream body;
    body << "{\"app_key\":\"" << config_.app_key << "\","
         << "\"timestamp\":\"" << timestamp << "\","
         << "\"nonce\":\"" << nonce << "\","
         << "\"signature\":\"" << signature << "\"}";

    std::string resp_body;
    std::string api_path = "/api/v5/robotLogic/sign-token";

    std::string host = config_.api_domain;
    int port = 443;
    if (host.find("https://") == 0) host = host.substr(8);
    else if (host.find("http://") == 0) host = host.substr(7);
    size_t colon = host.find(':');
    if (colon != std::string::npos) {
        port = util::safe_stoi(host.substr(colon + 1), port);
        host = host.substr(0, colon);
    }

    // 生成 instance_id (1-1000)
    std::string instance_id = std::to_string(rand() % 1000 + 1);

    int ret;
#ifdef YUANBAO_NO_OPENSSL
    {
        std::ostringstream cmd;
        cmd << "curl -s -k -X POST \"https://" << host << ":" << port << api_path << "\""
            << " -H \"Content-Type: application/json\""
            << " -H \"X-AppVersion: 1.0.11\""
            << " -H \"X-OperationSystem: linux\""
            << " -H \"X-Instance-Id: " << instance_id << "\""
            << " -H \"X-Bot-Version: 2026.3.22\""
            << " -d '" << body.str() << "'";
        FILE* fp = popen(cmd.str().c_str(), "r");
        if (!fp) return false;
        char buf2[65536];
        size_t n2 = fread(buf2, 1, sizeof(buf2) - 1, fp);
        buf2[n2] = '\0';
        pclose(fp);
        resp_body = std::string(buf2, n2);
        ret = 0;
    }
#else
    {
        std::map<std::string, std::string> extra;
        extra["X-AppVersion"] = "1.0.11";
        extra["X-OperationSystem"] = "linux";
        extra["X-Instance-Id"] = instance_id;
        extra["X-Bot-Version"] = "2026.3.22";
        ret = https_post(host, port, api_path, body.str(), extra, resp_body, 30000);
    }
#endif

    if (ret != 0) {
        std::cerr << "[Bot] 鉴权请求失败 ret=" << ret << "\n";
        return false;
    }

    JsonVal root;
    if (!json_parse(resp_body, root)) {
        std::cerr << "[Bot] 鉴权响应 JSON 解析失败\n"
                  << "[Bot] 原始响应: " << resp_body << "\n";
        return false;
    }

    // Python sender.py 检查 code == 0
    if (root["code"].asInt() == 0) {
        client_token_ = root["data"]["token"].asString();
        std::string bot_id = root["data"]["bot_id"].asString();
        if (!bot_id.empty()) {
            // 自动获取 YUANBAO_ID：鉴权响应中的 bot_id 回写 config（无需硬编码）
            bool changed = (config_.yuanbao_id != bot_id);
            config_.yuanbao_id = bot_id;
            // ← 多 Bot：同时回写 BOTS 数组的当前 Bot（config 由 BOTS 统一管理）
            if (changed && current_bot_index_ >= 0
                && current_bot_index_ < (int)config_.bots.size()) {
                config_.bots[current_bot_index_].yuanbao_id = bot_id;
            }
            if (changed) save_config();
        }
        std::cerr << "[DEBUG] token length: " << client_token_.size() << "\n";
        std::cerr << "[DEBUG] token preview: " << client_token_.substr(0, 50) << "...\n";
        std::cout << "[Bot] 鉴权成功! Bot ID: " << bot_id
                  << " token: " << client_token_.substr(0, 8) << "...\n";
        return true;
    }

    std::cerr << "[Bot] 鉴权失败 code=" << root["code"].asInt()
              << " msg=" << root["msg"].asString() << "\n"
              << "[Bot] 请求体: " << body.str() << "\n"
              << "[Bot] 响应体: " << resp_body << "\n";
    return false;
}

// =====================================================================
//  Bot WebSocket 客户端
// =====================================================================
bool YuanbaoServer::bot_ws_connect() {
    auth_response_received_ = false;
    if (config_.ws_url.empty()) {
        std::cerr << "[Bot] WS_URL 未配置\n"; return false;
    }

    std::string url = config_.ws_url;
    bool is_ssl = (url.find("wss://") == 0 || url.find("https://") == 0);
    if (url.find("wss://") == 0) url = url.substr(6);
    else if (url.find("https://") == 0) url = url.substr(8);
    else if (url.find("ws://") == 0) url = url.substr(5);

    std::string host, path = "/"; int port = 443;
    size_t slash = url.find('/');
    size_t colon_pos = url.find(':');
    if (colon_pos != std::string::npos && (slash == std::string::npos || colon_pos < slash)) {
        host = url.substr(0, colon_pos);
        port = util::safe_stoi(url.substr(colon_pos + 1,
                             slash == std::string::npos ? std::string::npos : slash - colon_pos - 1), port);
        if (slash != std::string::npos) path = url.substr(slash);
    } else {
        host = slash != std::string::npos ? url.substr(0, slash) : url;
        if (slash != std::string::npos) path = url.substr(slash);
        if (!is_ssl) port = 80;
    }

    bot_ws_fd_ = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (bot_ws_fd_ < 0) return false;
    yb_platform::set_recv_timeout(bot_ws_fd_, 15000);
    yb_platform::set_send_timeout(bot_ws_fd_, 15000);

    struct hostent* he = gethostbyname(host.c_str());
    if (!he) { close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false; }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    memcpy(&addr.sin_addr, he->h_addr, (size_t)he->h_length);

    if (connect(bot_ws_fd_, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false;
    }

#ifndef YUANBAO_NO_OPENSSL
    if (is_ssl) {
        bot_ws_ssl_ctx_ = SSL_CTX_new(TLS_client_method());
        if (!bot_ws_ssl_ctx_) { close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false; }
        SSL_CTX_set_min_proto_version(bot_ws_ssl_ctx_, TLS1_2_VERSION);
        SSL_CTX_set_max_proto_version(bot_ws_ssl_ctx_, TLS1_2_VERSION);
        SSL_CTX_set_cipher_list(bot_ws_ssl_ctx_, 
            "ECDHE-RSA-AES128-GCM-SHA256:ECDHE-RSA-AES256-GCM-SHA384:"
            "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384:"
            "ECDHE-RSA-AES128-SHA256:ECDHE-RSA-AES256-SHA384");
        SSL_CTX_set_verify(bot_ws_ssl_ctx_, SSL_VERIFY_NONE, nullptr);
        SSL_CTX_set_options(bot_ws_ssl_ctx_, SSL_OP_NO_COMPRESSION | SSL_OP_NO_TICKET);
        bot_ws_ssl_ = SSL_new(bot_ws_ssl_ctx_);
        if (!bot_ws_ssl_) { SSL_CTX_free(bot_ws_ssl_ctx_); close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false; }
        SSL_set_fd(bot_ws_ssl_, bot_ws_fd_);
        SSL_set_tlsext_host_name(bot_ws_ssl_, host.c_str());  // SNI
        if (SSL_connect(bot_ws_ssl_) != 1) {
            SSL_free(bot_ws_ssl_); SSL_CTX_free(bot_ws_ssl_ctx_); bot_ws_ssl_ = nullptr; bot_ws_ssl_ctx_ = nullptr;
            close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false;
        }
    }
#endif

    std::string ws_key = util::random_id(16);
    ws_key = proto::base64_encode((uint8_t*)ws_key.data(), ws_key.size());

    std::ostringstream req;
    req << "GET " << path << " HTTP/1.1\r\n";
    if (port == 443 || port == 80) req << "Host: " << host << "\r\n";
    else req << "Host: " << host << ":" << port << "\r\n";
    req << "Upgrade: websocket\r\n"
        << "Connection: Upgrade\r\n"
        << "Sec-WebSocket-Key: " << ws_key << "\r\n"
        << "Sec-WebSocket-Version: 13\r\n"
        << "Origin: https://" << host << "\r\n"
        << "\r\n";
    std::string req_str = req.str();

#ifndef YUANBAO_NO_OPENSSL
    if (is_ssl && bot_ws_ssl_) {
        if (SSL_write(bot_ws_ssl_, req_str.data(), (int)req_str.size()) < 0) {
            SSL_free(bot_ws_ssl_); SSL_CTX_free(bot_ws_ssl_ctx_); bot_ws_ssl_ = nullptr; bot_ws_ssl_ctx_ = nullptr;
            close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false;
        }
        char resp_buf[1024];
        int n = SSL_read(bot_ws_ssl_, resp_buf, sizeof(resp_buf) - 1);
        if (n <= 0) {
            SSL_free(bot_ws_ssl_); SSL_CTX_free(bot_ws_ssl_ctx_); bot_ws_ssl_ = nullptr; bot_ws_ssl_ctx_ = nullptr;
            close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false;
        }
        resp_buf[n] = '\0';
        std::string resp_str(resp_buf, n);
        if (resp_str.find("101") == std::string::npos) {
            std::cerr << "[Bot] WebSocket 握手失败: " << resp_str.substr(0, 200) << "\n";
            SSL_free(bot_ws_ssl_); SSL_CTX_free(bot_ws_ssl_ctx_); bot_ws_ssl_ = nullptr; bot_ws_ssl_ctx_ = nullptr;
            close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false;
        }
    } else
#endif
    {
        if (YB_SEND(bot_ws_fd_, req_str.data(), req_str.size(), 0) < 0) {
            close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false;
        }
        char resp_buf[1024];
        int n = YB_RECV(bot_ws_fd_, resp_buf, sizeof(resp_buf) - 1, 0);
        if (n <= 0) { close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false; }
        resp_buf[n] = '\0';
        std::string resp_str(resp_buf, n);
        if (resp_str.find("101") == std::string::npos) {
            std::cerr << "[Bot] WebSocket 握手失败: " << resp_str.substr(0, 200) << "\n";
            close_socket(bot_ws_fd_); bot_ws_fd_ = -1; return false;
        }
    }

    std::cout << "[Bot] WebSocket 已建立 fd=" << bot_ws_fd_ << " (SSL=" << (is_ssl ? "yes" : "no") << ")\n";
    bot_connected_ = true;
    return true;
}

Bytes YuanbaoServer::bot_ws_build_auth() {
    Bytes auth_data = proto::encode_auth_bind(config_.yuanbao_id, client_token_);
    // cmd_type=0 (REQUEST), module="conn_access" — 与 Python sender.py 一致
    Bytes head = proto::encode_conn_head(0, "auth-bind", ++bot_seq_no_, util::random_hex_id(), "conn_access");
    Bytes body = proto::encode_conn_msg(head, auth_data);
    Bytes frame = proto::build_ws_frame(2, body);
    std::cerr << "[DEBUG] auth_data size: " << auth_data.size() << std::endl;
    std::cerr << "[DEBUG] head size: " << head.size() << std::endl;
    std::cerr << "[DEBUG] body size: " << body.size() << std::endl;
    std::cerr << "[DEBUG] frame size: " << frame.size() << std::endl;
    return frame;
}

// 构建命令同步消息 (sync_information)
Bytes YuanbaoServer::bot_ws_build_sync_info() {
    Bytes data;
    // field 1: syncType = 1 (SYNC_INFORMATION_TYPE_COMMANDS)
    bytes_append(data, proto::encode_uint32(1, 1));
    // field 2: botVersion
    bytes_append(data, proto::encode_string(2, "1.5"));
    // field 3: pluginVersion
    bytes_append(data, proto::encode_string(3, "1.0.0"));
    
    // field 11: sync_cmds_data { field 1: SyncCommandData { field 1:cmd, 2:desc } }
    Bytes cmd_item;
    bytes_append(cmd_item, proto::encode_string(1, "/help"));
    bytes_append(cmd_item, proto::encode_string(2, "显示帮助信息"));
    Bytes sync_cmds;
    bytes_append(sync_cmds, proto::encode_message(1, cmd_item)); // field 1: repeated commands
    bytes_append(data, proto::encode_message(11, sync_cmds));
    
    Bytes head = proto::encode_conn_head(0, "sync_information", ++bot_seq_no_, util::random_hex_id(), "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, data));
}

Bytes YuanbaoServer::bot_ws_build_ping() {
    Bytes head = proto::encode_conn_head(0, "ping", ++bot_seq_no_, util::random_hex_id(), "conn_access");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, {}));
}

Bytes YuanbaoServer::bot_ws_build_send_group_msg(const std::string& text, const std::string& group) {
    // Python: body 和 head 使用不同的 msg_id
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_send_group_msg(body_msg_id, group, config_.yuanbao_id, text);
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
}

Bytes YuanbaoServer::bot_ws_build_send_c2c_msg(const std::string& text, const std::string& to) {
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_send_c2c_msg(body_msg_id, to, config_.yuanbao_id, text);
    Bytes head = proto::encode_conn_head(0, "send_c2c_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
}

Bytes YuanbaoServer::bot_ws_build_sticker_msg(const std::string& sticker_json, const std::string& group,
                                              const std::string& at_user, const std::string& at_nick,
                                              const std::string& text) {
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_sticker_group_msg(body_msg_id, group, config_.yuanbao_id, sticker_json,
                                                 at_user, at_nick, text);
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
}

Bytes YuanbaoServer::bot_ws_build_get_members_msg(const std::string& group) {
    // 与 Python encode_get_group_member_list_req 一致：body = {1: group_code}
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_string(1, group);
    Bytes head = proto::encode_conn_head(0, "get_group_member_list", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
}

Bytes YuanbaoServer::bot_ws_build_query_group_info_msg(const std::string& group, const std::string& msg_id) {
    // 与 Python _build_query_group_info_req 一致：body = {1: group_code}
    // msg_id 由调用方生成并登记到 pending_query_groups_，响应按 msg_id 关联回写群名
    Bytes body = proto::encode_string(1, group);
    Bytes head = proto::encode_conn_head(0, "query_group_info", ++bot_seq_no_, msg_id, "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
}

bool YuanbaoServer::bot_ws_send_bytes(const Bytes& data) {
    if (bot_ws_fd_ < 0) { std::cerr << "[bot_ws_send_bytes] fd<0 发送失败\n"; return false; }
#ifndef YUANBAO_NO_OPENSSL
    if (bot_ws_ssl_) {
        // 与接收循环的 SSL_read 串行化（同一互斥量），避免并发读写同一 SSL 对象
        // 损坏其内部状态（曾导致 SSL 错误 5、SSL_write 永久阻塞、HTTP 请求线程全部卡死）
        std::lock_guard<std::mutex> _lk(bot_send_mu_);
        int sent = SSL_write(bot_ws_ssl_, data.data(), (int)data.size());
        if (sent != (int)data.size())
            std::cerr << "[bot_ws_send_bytes] SSL_write 短写/失败 sent=" << sent << " want=" << data.size() << "\n";
        return sent == (int)data.size();
    }
#endif
    ssize_t sent = YB_SEND(bot_ws_fd_, data.data(), data.size(), 0);
    if (sent != (ssize_t)data.size()) std::cerr << "[bot_ws_send_bytes] send 短写 sent=" << sent << " want=" << data.size() << "\n";
    return sent == (ssize_t)data.size();
}

bool YuanbaoServer::send_group_text(const std::string& group, const std::string& text) {
    if (group.empty() || text.empty()) return false;
    auto frame = bot_ws_build_send_group_msg(text, group);
    bool ok = bot_ws_send_bytes(frame);
    if (ok) record_sent_message(group, text);  // 服务端不推送 bot 自己的消息，主动记录
    return ok;
}

bool YuanbaoServer::send_c2c_text(const std::string& to, const std::string& text) {
    if (to.empty() || text.empty()) return false;
    auto frame = bot_ws_build_send_c2c_msg(text, to);
    bool ok = bot_ws_send_bytes(frame);
    // ← 修复：私聊发送记录带 peer（目标用户），供前端按人过滤历史
    if (ok) record_sent_c2c_message(to, text);
    return ok;
}

void YuanbaoServer::record_sent_message(const std::string& group, const std::string& text) {
    JsonVal empty_mi;
    record_sent_message(group, text, empty_mi);
}

// ← 修复：记录自己发送的消息（含贴纸等媒体）。此前贴纸发送成功后不记录，
//   导致自己发的贴纸在界面上不显示。
// ← 修复：获取 Bot 在群里的真实昵称。此前硬编码"元宝"，
//   但 Bot 在群里的昵称可能被修改（如群成员列表中的"测试"），
//   导致消息列表显示的 Bot 昵称与群成员列表不一致。
std::string YuanbaoServer::bot_display_name() {
    std::lock_guard<std::mutex> l(members_mu_);
    // 在所有群缓存中查找 Bot 自己的昵称（按群分别缓存，遍历查找）
    for (auto& kv : members_cache_map_) {
        for (auto& m : kv.second.members) {
            if (m.first == config_.yuanbao_id && !m.second.empty()) return m.second;
        }
    }
    return "元宝";
}

void YuanbaoServer::record_sent_message(const std::string& group, const std::string& text, const JsonVal& media_info) {
    JsonVal empty_q;
    record_sent_message(group, text, media_info, empty_q);
}

// ← 补：记录自己发送的带引用消息（quote = {sender_nickname, sender_id, msg_id, desc}），
//   否则自己发的引用消息在界面上无引用块/不显示。
void YuanbaoServer::record_sent_message(const std::string& group, const std::string& text,
                                        const JsonVal& media_info, const JsonVal& quote) {
    if (text.empty() && media_info.obj.empty()) return;
    JsonVal entry;
    entry["cmd"] = "send_group_message";
    entry["sender_id"] = config_.yuanbao_id;
    entry["sender_name"] = bot_display_name();
    entry["group_code"] = group;
    entry["content"] = text;
    if (!media_info.obj.empty()) entry["media_info"] = media_info;
    if (!quote.obj.empty()) entry["quote"] = quote;
    std::string ts = util::time_iso();
    entry["time"] = ts;
    entry["timestamp"] = ts;
    entry["msg_id"] = "self-" + util::random_hex_id();
    cache_message(entry);
    msg_logger_.log(entry);
}

// ← 补：私聊发送记录（带 peer，供前端按人过滤历史）
void YuanbaoServer::record_sent_c2c_message(const std::string& to, const std::string& text) {
    if (to.empty() || text.empty()) return;
    JsonVal entry;
    entry["cmd"] = "send_c2c_message";
    entry["sender_id"] = config_.yuanbao_id;
    entry["sender_name"] = bot_display_name();
    entry["group_code"] = "";
    entry["is_c2c"] = true;
    entry["c2c_peer"] = to;
    entry["content"] = text;
    std::string ts = util::time_iso();
    entry["time"] = ts;
    entry["timestamp"] = ts;
    entry["msg_id"] = "self-" + util::random_hex_id();
    cache_message(entry);
    msg_logger_.log(entry);
}

bool YuanbaoServer::send_group_sticker(const std::string& group, const std::string& sticker_json,
                                       const std::string& at_user, const std::string& at_nick,
                                       const std::string& text) {
    if (group.empty()) return false;
    auto frame = bot_ws_build_sticker_msg(sticker_json, group, at_user, at_nick, text);
    return bot_ws_send_bytes(frame);
}

// 与 Python sender.py `_get_upload_info` + `_upload_to_cos` 一致
bool YuanbaoServer::upload_media(const std::string& file_name, const std::string& file_data,
                                 std::string& out_url, std::string& out_uuid) {
    if (file_name.empty() || file_data.empty()) return false;
    if (!bot_sign_token()) return false;  // 确保有 token

    std::string file_id = util::random_hex_id();  // uuid4().hex
    out_uuid = file_id;

    std::string host = config_.api_domain;
    int port = 443;
    if (host.find("https://") == 0) host = host.substr(8);
    else if (host.find("http://") == 0) host = host.substr(7);
    size_t colon = host.find(':');
    if (colon != std::string::npos) {
        port = util::safe_stoi(host.substr(colon + 1), port);
        host = host.substr(0, colon);
    }

    std::string resp_body;
    std::map<std::string, std::string> extra;
    extra["X-ID"] = config_.yuanbao_id;
    extra["X-Token"] = client_token_;
    extra["X-Source"] = "web";
    extra["X-AppVersion"] = "2.0.1";
    extra["X-OperationSystem"] = "Linux";
    extra["X-Instance-Id"] = "99";

    std::ostringstream body;
    body << "{\"fileName\":" << json_quote(file_name)
         << ",\"fileId\":\"" << file_id << "\""
         << ",\"docFrom\":\"localDoc\",\"docOpenId\":\"\"}";

    std::string api_path = "/api/resource/genUploadInfo";
    int ret;
#ifdef YUANBAO_NO_OPENSSL
    {
        // 无 OpenSSL 时使用 curl 命令行（与 sign-token 一致）
        std::ostringstream cmd;
        cmd << "curl -s -k -X POST \"https://" << host << ":" << port << api_path << "\""
            << " -H \"Content-Type: application/json\""
            << " -H \"X-ID: " << config_.yuanbao_id << "\""
            << " -H \"X-Token: " << client_token_ << "\""
            << " -H \"X-Source: web\""
            << " -H \"X-AppVersion: 2.0.1\""
            << " -H \"X-OperationSystem: Linux\""
            << " -H \"X-Instance-Id: 99\""
            << " -d '" << body.str() << "'";
        FILE* fp = popen(cmd.str().c_str(), "r");
        if (!fp) return false;
        char buf2[65536];
        size_t n2 = fread(buf2, 1, sizeof(buf2) - 1, fp);
        buf2[n2] = '\0';
        pclose(fp);
        resp_body = std::string(buf2, n2);
        ret = 0;
    }
#else
    ret = https_request("POST", host, port, api_path, body.str(),
                        "application/json", extra, resp_body, 30000);
#endif

    if (ret != 0) {
        std::cerr << "[Bot] genUploadInfo 请求失败 ret=" << ret << "\n";
        return false;
    }

    // genUploadInfo 响应为平铺结构（无 code/data 包装，与 Python result.get("data", result) 一致）：
    // {"error":{},"isUploaded":false,"bucketName":...,"region":...,"location":...,
    //  "encryptTmpSecretId":...,"encryptTmpSecretKey":...,"encryptToken":...,
    //  "startTime":<num>,"expiredTime":<num>,"resourceUrl":...}
    JsonVal root;
    if (!json_parse(resp_body, root)) {
        std::cerr << "[Bot] genUploadInfo 响应解析失败: " << resp_body.substr(0, 300) << "\n";
        return false;
    }

    // 兼容两种结构：平铺响应（新接口）或 {code,data:{...}} 包装（旧接口）
    JsonVal data = root["data"];
    bool is_flat = data.empty() && !root.empty();
    const JsonVal& d = is_flat ? root : data;

    std::string secret_id = d["encryptTmpSecretId"].asString();
    std::string secret_key = d["encryptTmpSecretKey"].asString();
    std::string security_token = d["encryptToken"].asString();
    std::string start_time = d["startTime"].asString();
    std::string expired_time = d["expiredTime"].asString();
    std::string bucket = d["bucketName"].asString();
    std::string region = d["region"].asString();
    std::string location = d["location"].asString();
    std::string resource_url = d["resourceUrl"].asString();

    // startTime/expiredTime 是数字类型，asString() 取不到，需转字符串
    if (start_time.empty() || expired_time.empty()) {
        double st = d["startTime"].asDouble();
        double et = d["expiredTime"].asDouble();
        if (st > 0) start_time = std::to_string((long long)st);
        if (et > 0) expired_time = std::to_string((long long)et);
    }

    if (bucket.empty() || region.empty() || location.empty() || secret_key.empty()) {
        std::cerr << "[Bot] COS 凭证不完整: " << resp_body.substr(0, 300) << "\n";
        return false;
    }


    // COS 签名（与 Python _upload_to_cos 手动签名一致）
    std::string key_time = start_time + ";" + expired_time;
    std::string sign_key = hmac_sha1_hex(secret_key, key_time);
    std::string cos_host = bucket + ".cos." + region + ".myqcloud.com";
    std::string http_string = "put\n" + location + "\n\nhost=" + cos_host + "\n";
    std::string string_to_sign = "sha1\n" + key_time + "\n" + sha1_hex(http_string) + "\n";
    std::string signature = hmac_sha1_hex(sign_key, string_to_sign);

    std::string authorization =
        "q-sign-algorithm=sha1&q-ak=" + secret_id +
        "&q-sign-time=" + key_time +
        "&q-key-time=" + key_time +
        "&q-header-list=host&q-url-param-list=&q-signature=" + signature;
    if (!security_token.empty())
        authorization += "&x-cos-security-token=" + security_token;

    std::string upload_url = "https://" + cos_host + location;
    std::map<std::string, std::string> cos_headers;
    cos_headers["Authorization"] = authorization;
    if (!security_token.empty())
        cos_headers["x-cos-security-token"] = security_token;

    std::string cos_resp;
#ifdef YUANBAO_NO_OPENSSL
    {
        std::ostringstream cmd;
        cmd << "curl -s -k -X PUT \"" << upload_url << "\""
            << " -H \"Host: " << cos_host << "\""
            << " -H \"Authorization: " << authorization << "\""
            << " -H \"Content-Type: application/octet-stream\"";
        if (!security_token.empty())
            cmd << " -H \"x-cos-security-token: " << security_token << "\"";
        // 通过 stdin 传入二进制数据
        cmd << " --data-binary @-";
        FILE* fp = popen(cmd.str().c_str(), "w");
        if (!fp) return false;
        fwrite(file_data.data(), 1, file_data.size(), fp);
        pclose(fp);
        cos_resp = "";
        ret = 0;
    }
#else
    ret = https_request("PUT", cos_host, 443, location, file_data,
                        "application/octet-stream", cos_headers, cos_resp, 60000);
#endif
    if (ret != 0) {
        std::cerr << "[Bot] COS 上传失败 ret=" << ret << " resp=" << cos_resp.substr(0, 200) << "\n";
        return false;
    }


    // ← 修复：保存上传凭证，供 /api/image-proxy 对 _64 域图片重新签名 GET URL 下载
    {
        std::lock_guard<std::mutex> l(members_mu_);
        std::cerr << "[Bot] upload_media save sk=" << secret_key.substr(0, 4) << " keytime=" << key_time << "\n";
        cos_upload_region_ = region;
        cos_upload_bucket_ = bucket;
        cos_upload_location_ = location;
        cos_upload_secret_id_ = secret_id;
        cos_upload_secret_key_ = secret_key;
        cos_upload_token_ = security_token;
        cos_upload_key_time_ = key_time;
        cos_upload_expired_ = (int64_t)strtoll(expired_time.c_str(), nullptr, 10);
    }

    // ← 修复：对齐撤回提示的图片补发逻辑（handle_recall_notification）——
    //   直接用 genUploadInfo 返回的 resourceUrl（不 resolve、不签名）。
    //   撤回补发正是用 media_info.image_urls（resourceUrl）直接 send_group_image 成功，
    //   说明服务端能通过 resourceUrl 引用图片。
    out_url = resource_url;
    return true;
}

bool YuanbaoServer::send_group_image(const std::string& group, const std::string& url,
                                     const std::string& uuid, int size, int w, int h,
                                     const std::string& at_user, const std::string& at_nick) {
    if (group.empty() || url.empty()) return false;
    // 与 Python send_group_image_message / _build_at_message 一致
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body;
    bytes_append(body, proto::encode_string(1, body_msg_id));
    bytes_append(body, proto::encode_string(2, group));
    bytes_append(body, proto::encode_string(3, config_.yuanbao_id));
    bytes_append(body, proto::encode_string(4, ""));
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000000);
    bytes_append(body, proto::encode_string(5, std::to_string(rnd)));  // string 类型
    if (!at_user.empty())
        bytes_append(body, proto::encode_message(6, proto::encode_at_custom_elem(at_user, at_nick)));
    bytes_append(body, proto::encode_message(6, proto::encode_image_elem(url, uuid, size, w, h)));
    bytes_append(body, proto::encode_string(7, ""));
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    auto frame = proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
    bool ok = bot_ws_send_bytes(frame);
    if (ok) record_sent_message(group, "[图片] " + url);
    return ok;
}

bool YuanbaoServer::send_group_file(const std::string& group, const std::string& url,
                                    const std::string& file_name,
                                    const std::string& uuid, int file_size,
                                    const std::string& at_user, const std::string& at_nick) {
    if (group.empty() || url.empty()) return false;
    // 与 Python send_file → _build_file_msg / _build_at_message 一致
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body;
    bytes_append(body, proto::encode_string(1, body_msg_id));
    bytes_append(body, proto::encode_string(2, group));
    bytes_append(body, proto::encode_string(3, config_.yuanbao_id));
    bytes_append(body, proto::encode_string(4, ""));
    uint32_t rnd = (uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000000);
    bytes_append(body, proto::encode_string(5, std::to_string(rnd)));  // string 类型
    if (!at_user.empty())
        bytes_append(body, proto::encode_message(6, proto::encode_at_custom_elem(at_user, at_nick)));
    bytes_append(body, proto::encode_message(6, proto::encode_file_elem(url, uuid, file_size, file_name)));
    bytes_append(body, proto::encode_string(7, ""));
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    auto frame = proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
    bool ok = bot_ws_send_bytes(frame);
    if (ok) record_sent_message(group, "[文件] " + file_name);
    return ok;
}

bool YuanbaoServer::send_group_at(const std::string& group, const std::string& text,
                                  const std::string& user_id, const std::string& display_name) {
    // ← 修复：允许空文本（前端「@昵称」不带内容也可发送）
    if (group.empty() || user_id.empty()) return false;
    // 与 Python _build_at_message 完全一致：at_elem + text_elem（两个 field 6）
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_send_group_at_msg(
        body_msg_id, group, config_.yuanbao_id, text, user_id, display_name);
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    auto frame = proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
    bool ok = bot_ws_send_bytes(frame);
    // ← 修复：记录时补上 @ 前缀（对齐收到消息的 "@昵称 文本" 格式），
    //   否则自己发送的 @ 消息在消息面板中不显示 @
    if (ok) {
        std::string at_display = display_name.empty() ? user_id : display_name;
        record_sent_message(group, "@" + at_display + " " + text);
    }
    return ok;
}

bool YuanbaoServer::send_group_multi_at(const std::string& group, const std::string& text,
                                        const std::vector<std::pair<std::string, std::string>>& at_users) {
    if (group.empty() || at_users.empty()) return false;
    // 与 Python _build_multi_at_message 一致：多个 at_elem + text_elem
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_send_group_multi_at_msg(
        body_msg_id, group, config_.yuanbao_id, text, at_users);
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    auto frame = proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
    bool ok = bot_ws_send_bytes(frame);
    // ← 修复：记录时补上所有 @ 前缀，与收到的批量 @ 消息显示格式一致
    if (ok) {
        std::string ats;
        for (auto& u : at_users) {
            ats += "@" + (u.second.empty() ? u.first : u.second) + " ";
        }
        record_sent_message(group, ats + text);
    }
    return ok;
}

bool YuanbaoServer::send_group_parts(const std::string& group, const std::vector<proto::SendPart>& parts) {
    if (group.empty() || parts.empty()) return false;
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_send_group_parts_msg(
        body_msg_id, group, config_.yuanbao_id, parts);
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    auto frame = proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
    bool ok = bot_ws_send_bytes(frame);
    // 记录日志：按片段顺序还原 "@昵称" 与文本，保持原始位置
    if (ok) {
        std::string log;
        for (auto& p : parts) {
            if (p.type == 1)
                log += "@" + (p.display.empty() ? p.user_id : p.display);
            else
                log += p.text;
        }
        record_sent_message(group, log);
    }
    return ok;
}

void YuanbaoServer::bot_ws_recv_loop() {
    try {
    std::vector<char> buf(32768, 0);
    size_t buf_pos = 0;
    int64_t last_ping = util::now_ms();

    while (bot_running_.load() && bot_ws_fd_ >= 0) {
        if (util::now_ms() - last_ping > 70000) {
            auto ping_frame = bot_ws_build_ping();
            bot_ws_send_bytes(ping_frame);
            last_ping = util::now_ms();
        }

#ifndef YUANBAO_NO_OPENSSL
        if (bot_ws_ssl_) {
            // 用 select 等待数据，避免阻塞
            { fd_set rfds; FD_ZERO(&rfds); FD_SET((unsigned)bot_ws_fd_, &rfds);
              struct timeval tv; tv.tv_sec = 2; tv.tv_usec = 0;
              if (select(bot_ws_fd_ + 1, &rfds, nullptr, nullptr, &tv) <= 0) continue; }
            
            int n;
            {
                // 与发送线程串行化，避免同一 SSL 对象并发读写
                std::lock_guard<std::mutex> _lk(bot_send_mu_);
                n = SSL_read(bot_ws_ssl_, buf.data() + buf_pos, (int)(buf.size() - buf_pos) - 1);
            }
            if (n <= 0) {
                if (n == 0) { std::cerr << "[Bot] SSL 关闭\n"; bot_connected_ = false; break; }
                int e = SSL_get_error(bot_ws_ssl_, n);
                if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) continue;
                if (e == SSL_ERROR_ZERO_RETURN) { std::cerr << "[Bot] SSL 零返回\n"; bot_connected_ = false; break; }
                std::cerr << "[Bot] SSL 错误 " << e << "\n"; bot_connected_ = false; break;
            }
            buf_pos += (size_t)n;

            // 解析所有完整帧
            size_t pos = 0;
            while (pos < buf_pos) {
                size_t consumed = 0;
                proto::WSFrame frame = proto::parse_ws_frame((uint8_t*)buf.data() + pos, buf_pos - pos, consumed);
                if (consumed == 0) break;
                pos += consumed;
                if (frame.opcode == 8) {  // close frame
                    std::cerr << "[Bot] 收到 close 帧, payload=" << frame.payload.size() << "\n";
                    // 回应 close
                    Bytes close_resp = proto::build_ws_frame(8, frame.payload, true);
                    bot_ws_send_bytes(close_resp);
                    bot_connected_ = false;
                    break;
                }
                if (frame.opcode == 9) {  // ping → pong
                    Bytes pong = proto::build_ws_frame(10, frame.payload, true);
                    bot_ws_send_bytes(pong);
                    continue;
                }
                if (!frame.payload.empty()) { bot_handle_frame(frame.payload); last_ping = util::now_ms(); }
            }
            if (!bot_connected_.load()) break;  // close frame 处理后退出
            if (pos > 0) {
                if (pos < buf_pos) memmove(buf.data(), buf.data() + pos, buf_pos - pos);
                buf_pos -= pos;
            }
            if (buf_pos >= buf.size() - 2048) buf_pos = 0;
            continue;
        }
#endif

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET((unsigned int)bot_ws_fd_, &rfds);
        struct timeval tv2; tv2.tv_sec = 5; tv2.tv_usec = 0;
        int sel = select(bot_ws_fd_ + 1, &rfds, nullptr, nullptr, &tv2);
        if (sel <= 0) continue;

        if (buf_pos >= buf.size()) buf_pos = 0;
        int n = recv(bot_ws_fd_, buf.data() + buf_pos, (int)(buf.size() - buf_pos), 0);
        if (n <= 0) {
            std::cerr << "[Bot] 连接断开，尝试重连...\n";
            bot_connected_ = false;
            close_socket(bot_ws_fd_); bot_ws_fd_ = -1;
            for (int i = 0; i < 3 && bot_running_.load(); i++) {
                std::this_thread::sleep_for(std::chrono::seconds(3));
                if (bot_ws_connect()) {
                    bot_ws_send_bytes(bot_ws_build_auth());
                    last_ping = util::now_ms();
                    break;
                }
            }
            break;
        }

        // ← 修复死循环：parse_ws_frame 内部会重置 pos（它把 pos 当纯输出），
        //   旧代码直接复用 pos 变量导致每轮都从缓冲区开头解析同一帧，永不推进。
        //   改用 consumed 输出参数 + 显式偏移，与上方 SSL 分支一致，正确逐帧消费。
        size_t pos = 0;
        while (pos < (size_t)n) {
            size_t consumed = 0;
            proto::WSFrame frame = proto::parse_ws_frame((uint8_t*)buf.data() + buf_pos + pos, (size_t)n - pos, consumed);
            if (consumed == 0) break;  // 数据不足，等待更多数据
            pos += consumed;
            if (!frame.payload.empty()) {
                bot_handle_frame(frame.payload);
                last_ping = util::now_ms();
            }
        }
        buf_pos = 0;
    }
    bot_connected_ = false;
    } catch (const std::exception& e) {
        std::cerr << "[Bot] recv_loop 异常: " << e.what() << "\n";
    } catch (...) {
        std::cerr << "[Bot] recv_loop 未知异常\n";
    }
}


void YuanbaoServer::bot_handle_frame(const Bytes& data) {
    if (data.empty()) return;

    // 1. 解码外层 ConnMsg（Protobuf）
    proto::DecodedMsg msg = proto::decode_conn_msg(data);
    
    // 如果 ConnMsg 解码失败，直接忽略
    if (msg.cmd.empty()) {
        std::cerr << "[Bot] RECV 解码失败, cmd 为空\n";
        return;
    }
    
    // 移除高频 hex 转储：每帧写 stderr（含成员列表 3KB 字节流）在 5 秒轮询下
    // 造成严重 IO 开销并放大卡顿，仅保留一次带 seq 的简要摘要供排查
    if (msg.cmd_type == 2) {
        // PUSH 消息（群消息等）也走此处，同样仅摘要
    }
    
    // 2. 根据 cmd_type 处理（与 Python sender.py 完全一致）
    int cmd_type = msg.cmd_type;  // 0=REQUEST, 1=RESPONSE, 2=PUSH
    std::string& cmd = msg.cmd;
    
    // Pong 响应
    if (cmd == "pong") return;

    // 服务端应用层 ping → 回 pong 保持连接（对照 Python websockets 库自动 pong）
    if (cmd == "ping") {
        Bytes pong_head = proto::encode_conn_head(1, "pong", ++bot_seq_no_, util::random_hex_id(), "conn_access");
        bot_ws_send_bytes(proto::build_ws_frame(2, proto::encode_conn_msg(pong_head)));
        return;
    }
    
    // Auth-bind 响应 → 发 sync（与 Python connect() 一致）
    if (cmd == "auth-bind") {
        auth_response_received_ = true;
        if (!msg.data.empty()) {
            // auth 数据为 token/IP 等 ASCII 文本，只保留可打印 ASCII，彻底避免乱码
            std::string ds(msg.data.begin(), msg.data.end());
            std::string clean;
            for (char ch : ds) {
                unsigned char uc = (unsigned char)ch;
                if (uc >= 32 && uc <= 126) clean += ch;
                else clean += '.';
            }
            if (clean.size() > 120) clean = clean.substr(0, 120);
            std::cerr << "[Bot] Auth: " << clean << "\n";
        }
        if (!sync_sent_) {
            sync_sent_ = true;
            bot_ws_send_bytes(bot_ws_build_sync_info());
    heartbeat_cleanup_stale();   // 连接就绪：清理上次进程残留的"思考中"气泡

            std::cerr << "[Bot] Sync 已发送\n";
        }
        return;
    }
    
    // GetGroupMemberList 响应 → 解析并缓存成员
    if (cmd == "get_group_member_list" && cmd_type == 1) {
        std::vector<std::pair<std::string, std::string>> members;
        auto fields = proto::decode_pb_message(msg.data.data(), msg.data.size());
        for (auto& f : fields) {
            if (f.fn == 3 && !f.sub_fields.empty()) {  // repeated Member
                std::string uid, nick;
                for (auto& sf : f.sub_fields) {
                    if (sf.fn == 1) uid = sf.str_val.empty() ? std::string(sf.bytes_val.begin(), sf.bytes_val.end()) : sf.str_val;
                    if (sf.fn == 2) nick = sf.str_val.empty() ? std::string(sf.bytes_val.begin(), sf.bytes_val.end()) : sf.str_val;
                }
                if (!uid.empty()) members.push_back({uid, nick});
            }
        }
        {
            std::lock_guard<std::mutex> l(members_mu_);
            // ← 修复：按群分别缓存（切换派后不同群不互相串缓存）
            std::string g = members_request_group_;
            if (g.empty()) g = config_.default_target();
            auto& entry = members_cache_map_[g];
            entry.members = std::move(members);
            entry.fetched_at = util::now_ms();
            members_response_ = true;
            members_fetched_at_ = entry.fetched_at;
        }
        members_cv_.notify_all();
        std::lock_guard<std::mutex> l(members_mu_);
        std::cerr << "[Bot] get_group_member_list 响应(" << members_request_group_
                  << "): " << members_cache_map_[members_request_group_].members.size() << " 人\n";
        return;
    }

    // QueryGroupInfo 响应 → 解析群名与群主 user_id（与 Python _decode_query_group_info_rsp 一致）
    if (cmd == "query_group_info" && cmd_type == 1) {
        std::string owner_id;
        std::string group_name;
        auto fields = proto::decode_pb_message(msg.data.data(), msg.data.size());
        for (auto& f : fields) {
            if (f.fn == 3 && !f.sub_fields.empty()) {  // GroupInfo 嵌套消息
                for (auto& sf : f.sub_fields) {
                    if (sf.fn == 1)  // group_name
                        group_name = sf.str_val.empty() ? std::string(sf.bytes_val.begin(), sf.bytes_val.end()) : sf.str_val;
                    else if (sf.fn == 2)  // group_owner_user_id
                        owner_id = sf.str_val.empty() ? std::string(sf.bytes_val.begin(), sf.bytes_val.end()) : sf.str_val;
                }
            }
        }
        // ← 修复竞态：按 msg_id 关联到发送时登记的群号（多群并发查询不再张冠李戴）
        std::string target_group;
        bool matched = false;
        {
            std::lock_guard<std::mutex> l(members_mu_);
            auto pit = pending_query_groups_.find(msg.msg_id);
            if (pit != pending_query_groups_.end()) {
                target_group = pit->second;
                pending_query_groups_.erase(pit);
                matched = true;
            }
        }
        // ← 主群概念已移除：查询目标即默认目标群，响应直接更新群信息
        {
            std::lock_guard<std::mutex> l(members_mu_);
            if (matched) {
                // 按群更新 owner/name（写入该群的成员缓存条目，群信息与成员同群）
                auto& entry = members_cache_map_[target_group];
                if (!owner_id.empty()) entry.owner_id = owner_id;
                if (!group_name.empty()) entry.group_name = group_name;
                // 兼容旧引用：默认目标群的 owner/name 同步到旧字段
                if (target_group == config_.default_target()) {
                    if (!owner_id.empty()) members_owner_id_ = owner_id;
                    if (!group_name.empty()) members_group_name_ = group_name;
                }
            }
            if (matched && !group_name.empty())
                known_groups_[target_group] = group_name;
            group_info_response_ = true;
        }
        members_cv_.notify_all();
        if (matched) persist_known_groups();   // ← 群名更新后落盘
        std::cerr << "[Bot] query_group_info 响应" << (matched ? " (matched=" + target_group + ")" : " (未匹配)")
                  << ": name=" << (group_name.empty() ? "(无)" : group_name)
                  << " owner=" << (owner_id.empty() ? "(无)" : owner_id.substr(0, 24)) << "\n";
        return;
    }
    
    // 3. PUSH 消息（群消息/C2C 消息推送）
    // Python: data 字段是 JSON 字符串
    if (cmd_type == 2 && !msg.data.empty()) {
        std::string json_str(msg.data.begin(), msg.data.end());
        JsonVal push_json;
        if (!json_parse(json_str, push_json)) {
            std::cerr << "[Bot] PUSH JSON 解析失败: " << json_str.substr(0, 100) << "\n";
            return;
        }
        
        // 提取基本字段（与 Python sender.py 一致）
        std::string sender_name = push_json["sender_nickname"].asString();
        std::string sender_id   = push_json["from_account"].asString();
        std::string group_code  = push_json["group_code"].asString();
        std::string msg_id_s    = push_json["msg_id"].asString();

        // ← 修复：撤回事件通知（对齐 Python group_monitor.py 的 Group.CallbackAfterRecallMsg）
        //   兼容多种回调命令字段名与值，并支持缺失回调字段但含撤回列表结构的兜底判定
        bool is_recall = false;
        std::string cb = push_json["callback_command"].asString();
        if (cb.empty()) cb = push_json["CallbackCommand"].asString();
        if (cb == "Group.CallbackAfterRecallMsg" || cb == "Group.CallbackAfterRecallMsgEx"
            || cb == "Group.CallbackRecallMsg") {
            is_recall = true;
        } else if (cb.empty()
                   && (!push_json["recall_msg_seq_list"].arr.empty() || !push_json["MsgSeqList"].arr.empty())
                   && !push_json["group_code"].asString().empty()) {
            // 无回调命令字段但结构上确实是撤回事件（含撤回列表 + 群号）
            is_recall = true;
        }
        if (is_recall) {
            handle_recall_notification(push_json);
            return;
        }

        // ← 修复：多群聊监听。任何群消息都说明 bot 在该群，先把群号记入 known_groups_；
        //   群名查询统一由 /api/groups 串行处理（按 msg_id 关联），PUSH 不再发异步查询，
        //   避免 PUSH 查询与前端 /api/groups、/api/members 并发导致群名错乱
        if (!group_code.empty()) {
            bool is_new = false;
            {
                std::lock_guard<std::mutex> l(members_mu_);
                if (!known_groups_.count(group_code)) { known_groups_[group_code] = ""; is_new = true; }
            }
            if (is_new) persist_known_groups();   // ← 落盘，重启不丢失
            // 自动获取监听群：← 修改：新发现的群始终自动加入监听列表
            //   （所有 Bot 一直保持监听所有已加入群，不因手动开关过而漏掉新群）
            // listen_groups 会被 bot 线程与桥线程同时读写：push_back 触发扩容时
            // 若另一线程正在迭代就是悬垂访问。统一用 members_mu_ 保护。
            bool listen_added = false;
            {
                std::lock_guard<std::mutex> l(members_mu_);
                if (is_new && !config_.is_listening(group_code)) {
                    config_.listen_groups.push_back(group_code);
                    listen_added = true;
                }
            }
            if (listen_added) save_config();   // 落盘放在锁外，避免持锁做文件 IO
        }
        // ← 修复：按监听群列表过滤（多群监听）
        //   群消息 group_code 非空且不在 listen_groups → 只记录群、不记录消息，避免账号所在的
        //   其他群消息被记录/触发 AI 回复（即前端"不存在的消息"的来源）
        if (!group_code.empty() && !config_.is_listening(group_code)) {
            std::cerr << "[Bot] 忽略非监听群消息 (group=" << group_code << ")\n";
            return;
        }

        // 去重
        if (!msg_id_s.empty()) {
            std::lock_guard<std::mutex> l(seen_mu_);
            if (seen_msg_ids_.count(msg_id_s)) return;
            seen_msg_ids_.insert(msg_id_s);
            if (seen_msg_ids_.size() > 2000) {
                auto it = seen_msg_ids_.begin();
                for (int i = 0; i < 500 && it != seen_msg_ids_.end(); ++i, ++it);
                seen_msg_ids_.erase(seen_msg_ids_.begin(), it);
            }
        }
        
        // 解析 msg_body（与 Python 一致）
        std::string content;
        JsonVal media_info;
        // ← 补：引用消息。TIMReplyElem 携带被引用消息的信息（发送者/ID/内容），
        //   提取后写入 log_entry["quote"]，前端据此渲染引用块。
        JsonVal quote_info;
        auto extract_quote_desc = [](const JsonVal& body_arr) -> std::string {
            std::string d;
            if (!body_arr.arr.empty()) {
                for (auto& el : body_arr.arr) {
                    std::string emt = el["msg_type"].asString();
                    if (emt == "TIMTextElem") {
                        d += el["msg_content"]["text"].asString();
                    } else if (emt == "TIMImageElem") {
                        d += "[图片]";
                    } else if (emt == "TIMFaceElem") {
                        d += "[贴纸]";
                    } else if (emt == "TIMFileElem") {
                        d += "[文件]";
                    } else if (emt == "TIMVideoFileElem") {
                        d += "[视频]";
                    }
                }
            }
            return d;
        };
        if (!push_json["msg_body"].arr.empty()) {
            for (auto& elem : push_json["msg_body"].arr) {
                std::string mt = elem["msg_type"].asString();
                if (mt == "TIMReplyElem" || mt == "TIMReplyElemEx" || mt == "ReplyElem") {
                    // 引用（回复）元素：被引用消息 ID / 发送者 / 内容
                    JsonVal rc = elem["msg_content"];
                    std::string rid = rc["reply_msg_id"].asString();
                    if (rid.empty()) rid = rc["replyMsgID"].asString();
                    if (rid.empty()) rid = rc["ReplyMsgID"].asString();
                    std::string rsid = rc["reply_sender_id"].asString();
                    if (rsid.empty()) rsid = rc["replySenderID"].asString();
                    if (rsid.empty()) rsid = rc["ReplySenderID"].asString();
                    std::string rsname = rc["reply_sender_nickname"].asString();
                    if (rsname.empty()) rsname = rc["replySenderNickname"].asString();
                    if (rsname.empty()) rsname = rc["ReplySenderNickname"].asString();
                    std::string qd = extract_quote_desc(rc["reply_msg_body"]);
                    if (qd.empty()) qd = rc["reply_msg_content"].asString();
                    if (qd.empty()) qd = rc["reply_text"].asString();
                    if (qd.empty()) qd = rc["desc"].asString();
                    if (!rid.empty()) quote_info["msg_id"] = rid;
                    if (!rsid.empty()) quote_info["sender_id"] = rsid;
                    if (!rsname.empty()) quote_info["sender_nickname"] = rsname;
                    if (!qd.empty()) quote_info["desc"] = qd;
                } else if (mt == "TIMTextElem") {
                    std::string txt = elem["msg_content"]["text"].asString();
                    if (!txt.empty()) content += txt;
                } else if (mt == "TIMCustomElem") {
                    // ← 修复：对齐 Python _extract_text 的自定义元素处理。
                    //   elem_type==1002 是 @消息（取 text）；其他类型取 text/content/tips；
                    //   data 解析失败时追加原始 data 字符串——原实现直接丢弃，
                    //   导致含自定义元素的消息内容从中间丢失（"从中间被截断"）。
                    std::string ds = elem["msg_content"]["data"].asString();
                    JsonVal cd;
                    if (!ds.empty() && json_parse(ds, cd) && !cd.obj.empty()) {
                        if (cd["elem_type"].asInt() == 1002) {
                            std::string t = cd["text"].asString();
                            if (!t.empty()) content += t + " ";
                        } else {
                            std::string t = cd["text"].asString();
                            if (t.empty()) t = cd["content"].asString();
                            if (t.empty()) t = cd["tips"].asString();
                            if (!t.empty()) content += t + " ";
                        }
                    } else if (!ds.empty()) {
                        // 解析失败：保留原始 data，避免内容丢失
                        content += ds + " ";
                    }
                } else if (mt == "TIMFaceElem") {
                    // ← 补：解析贴纸 media_info（对齐 Python _extract_media_info）
                    //   贴纸信息在 msg_content.data 内嵌 JSON：{sticker_id, name, package_id}
                    std::string face_name;
                    std::string fd_str = elem["msg_content"]["data"].asString();
                    if (!fd_str.empty()) {
                        JsonVal fd;
                        if (json_parse(fd_str, fd)) {
                            face_name = fd["name"].asString();
                            if (face_name.empty()) face_name = fd["face_name"].asString();
                            media_info["type"] = "sticker";
                            media_info["sticker_id"] = fd["sticker_id"].asString();
                            media_info["sticker_name"] = face_name;
                            media_info["package_id"] = fd["package_id"].asString();
                        }
                    }
                    if (face_name.empty()) face_name = elem["msg_content"]["name"].asString();
                    content += face_name.empty() ? "[贴纸]" : ("[贴纸:" + face_name + "]");
                } else if (mt == "TIMImageElem") {
                    content += "[图片]";
                    // ← 补：解析图片媒体信息，前端可渲染缩略图（对齐 Python media_info）
                    std::string url;
                    int iw = 0, ih = 0, isz = 0;
                    for (auto& ii : elem["msg_content"]["image_info_array"].arr) {
                        std::string u = ii["url"].asString();
                        if (!u.empty()) {
                            url = u;
                            iw = ii["width"].asInt();
                            ih = ii["height"].asInt();
                            isz = ii["size"].asInt();
                        }
                    }
                    if (!url.empty()) {
                        JsonVal urls;
                        JsonVal uv; uv.v = url;
                        urls.arr.push_back(uv);
                        media_info["type"] = "image";
                        media_info["image_urls"] = urls;
                        media_info["image_uuid"] = elem["msg_content"]["uuid"].asString();
                        media_info["image_width"] = iw;
                        media_info["image_height"] = ih;
                        media_info["image_size"] = isz;
                    }
                } else if (mt == "TIMFileElem") {
                    // ← 补：解析文件 media_info（对齐 Python _extract_media_info）
                    std::string fn = elem["msg_content"]["file_name"].asString();
                    media_info["type"] = "file";
                    media_info["file_url"] = elem["msg_content"]["url"].asString();
                    media_info["file_name"] = fn;
                    media_info["file_uuid"] = elem["msg_content"]["uuid"].asString();
                    media_info["file_size"] = elem["msg_content"]["file_size"].asInt();
                    content += fn.empty() ? "[文件]" : ("[文件:" + fn + "]");
                } else if (mt == "TIMVideoFileElem") {
                    // ← 补：解析视频 media_info（对齐 Python _extract_media_info）
                    std::string vn = elem["msg_content"]["file_name"].asString();
                    media_info["type"] = "video";
                    media_info["url"] = elem["msg_content"]["url"].asString();
                    media_info["uuid"] = elem["msg_content"]["uuid"].asString();
                    media_info["size"] = elem["msg_content"]["file_size"].asInt();
                    media_info["name"] = vn;
                    content += vn.empty() ? "[视频]" : ("[视频:" + vn + "]");
                }
            }
        }
        
        // ← 补：代理转发模式（对齐 Python /auto yb on）
        //   非默认目标群的群消息转发到默认目标群（监听列表第一项，AI 图片/代理均走此群），
        //   元宝的回复按 FIFO 顺序回传到原群
        // ← 主群概念已移除：转发目标改为默认目标群（监听列表第一项）
        if (forward_enabled_ && !group_code.empty()
            && sender_id != config_.yuanbao_id
            && group_code != config_.default_target() && !content.empty()) {
            bool pass = true;
            if (forward_at_only_) {
                // 仅艾特元宝时转发
                pass = false;
                for (auto& elem : push_json["msg_body"].arr) {
                    if (elem["msg_type"].asString() != "TIMCustomElem") continue;
                    JsonVal cd;
                    if (json_parse(elem["msg_content"]["data"].asString(), cd)
                        && cd["elem_type"].asInt() == 1002
                        && cd["user_id"].asString() == config_.yuanbao_id) { pass = true; break; }
                }
            }
            if (pass) {
                std::string fwd_text = "[转发] " + sender_name + ": " + content;
                // forward_at_yuanbao_ 开启时 @元宝，确保元宝回复（对齐 Python 代理模式）
                bool ok = (forward_at_yuanbao_ && !config_.yuanbao_id.empty())
                          ? send_group_at(config_.default_target(), fwd_text, config_.yuanbao_id, "元宝")
                          : send_group_text(config_.default_target(), fwd_text);
                std::cerr << "[Forward] 转发到 " << config_.default_target()
                          << " (" << (ok ? "OK" : "FAIL") << ")\n";
                if (ok) {
                    std::lock_guard<std::mutex> l(forward_mu_);
                    forward_queue_.push_back(std::make_pair(group_code, msg_id_s));
                }
            }
        }
        // ← 补：元宝回复回传（代理转发模式，FIFO 顺序匹配）
        if (forward_enabled_ && sender_id == config_.yuanbao_id && !content.empty()) {
            std::string orig_group, ref_id;
            {
                std::lock_guard<std::mutex> l(forward_mu_);
                if (!forward_queue_.empty()) {
                    orig_group = forward_queue_.front().first;
                    ref_id = forward_queue_.front().second;
                    forward_queue_.pop_front();
                }
            }
            if (!orig_group.empty()) {
                bool ok = send_group_reply(orig_group, content, ref_id);
                // ← 补：回传引用消息也主动记录，否则界面不显示（与 /api/send-reply 一致）
                if (ok) {
                    JsonVal empty_mi;
                    record_sent_message(orig_group, content, empty_mi, build_quote_from_cache(ref_id));
                }
                std::cerr << "[Forward] 元宝回复回传 -> " << orig_group
                          << " (" << (ok ? "OK" : "FAIL") << ")\n";
            }
        }

        std::cerr << "[Bot] 收到消息: " << sender_name << "(" << sender_id 
                  << ") in " << group_code << ": " << content.substr(0, 80) << "\n";
        
        JsonVal log_entry;
        std::string ts_str = util::time_iso();
        log_entry["msg_id"] = msg_id_s;
        // ← 修复：缓存 msg_seq（撤回匹配关键字段；兼容大写 MsgSeq，如腾讯云标准）
        int msg_seq = push_json["msg_seq"].asInt();
        if (msg_seq <= 0) msg_seq = push_json["MsgSeq"].asInt();
        if (msg_seq > 0) log_entry["msg_seq"] = msg_seq;
        log_entry["timestamp"] = ts_str;   // 日志用
        log_entry["time"] = ts_str;        // 前端 renderMessages 读 m.time
        log_entry["cmd"] = cmd; log_entry["sender_name"] = sender_name;
        log_entry["sender_id"] = sender_id; log_entry["group_code"] = group_code;
        log_entry["content"] = content;
        // ← 修复：标识私聊消息（group_code 为空 = C2C 私聊），记录对方 ID 供前端按人过滤历史
        bool is_c2c = group_code.empty();
        if (is_c2c) { log_entry["is_c2c"] = true; log_entry["c2c_peer"] = sender_id; }
        if (!media_info.obj.empty()) log_entry["media_info"] = media_info;
        // ← 补：引用信息（TIMReplyElem），前端渲染引用块
        if (!quote_info.obj.empty()) log_entry["quote"] = quote_info;
        msg_logger_.log(log_entry); cache_message(log_entry);
        // 思考气泡改由前端手动控制（POST /api/bubble），这里不再自动点亮/收起

        return;
    }
    
    // 4. 其他消息（日志）
    if (!msg.data.empty()) {
        std::string ds(msg.data.begin(), msg.data.end());
        std::cerr << "[Bot] msg: cmd=" << cmd << " module=" << msg.module 
                  << " type=" << cmd_type << " data=" << ds.substr(0, 100) << "\n";
    }
}

// ← 修复：撤回事件通知（对齐 Python group_monitor.py _send_recall_notification）
//   兼容多种字段名：群号 group_code/GroupId、撤回者 sender_nickname/Operator_Account、
//   列表 recall_msg_seq_list/MsgSeqList、条目 msg_seq/MsgSeq、msg_id/MsgId。
//   撤回的消息若是图片则尝试补发原图，其余情况发送文字通知（含 fence 防渲染）
void YuanbaoServer::handle_recall_notification(const JsonVal& push_json) {
    if (!config_.recall_monitor_enabled) {
        std::cerr << "[Bot] 撤回事件已忽略（撤回监控开关未开启）\n";
        return;
    }
    std::string group_code = push_json["group_code"].asString();
    if (group_code.empty()) group_code = push_json["GroupId"].asString();
    if (group_code.empty()) {
        std::cerr << "[Bot] 撤回事件缺少群号 group_code/GroupId\n";
        return;
    }
    std::string operator_name = push_json["sender_nickname"].asString();
    if (operator_name.empty()) operator_name = push_json["Operator_Account"].asString();
    if (operator_name.empty()) operator_name = push_json["from_account"].asString();

    const JsonVal* list = nullptr;
    if (!push_json["recall_msg_seq_list"].arr.empty()) list = &push_json["recall_msg_seq_list"];
    else if (!push_json["MsgSeqList"].arr.empty()) list = &push_json["MsgSeqList"];
    if (!list) {
        std::cerr << "[Bot] 撤回事件缺少 recall_msg_seq_list/MsgSeqList\n";
        return;
    }
    std::cerr << "[Bot] 撤回事件: group=" << group_code << " 撤回者=" << operator_name
              << " 条数=" << list->arr.size() << "\n";

    for (auto& item : list->arr) {
        std::string recalled_id = item["msg_id"].asString();
        if (recalled_id.empty()) recalled_id = item["MsgId"].asString();
        int64_t recalled_seq = item["msg_seq"].asInt();
        if (recalled_seq <= 0) recalled_seq = item["MsgSeq"].asInt();

        // 从消息缓存找回原消息（含 media_info）——按群 + msg_id/msg_seq 双条件匹配
        JsonVal orig;
        bool found = false;
        {
            std::lock_guard<std::mutex> l(msg_mu_);
            for (auto& m : msg_cache_) {
                if (m["group_code"].asString() != group_code) continue;
                if (!recalled_id.empty() && m["msg_id"].asString() == recalled_id) { orig = m; found = true; break; }
                if (recalled_seq > 0 && m["msg_seq"].asInt() == recalled_seq) { orig = m; found = true; break; }
            }
        }

        std::string notif;
        if (found) {
            std::string orig_content = orig["content"].asString();
            std::string orig_sender = orig["sender_name"].asString();
            if (orig_sender.empty()) orig_sender = orig["sender_id"].asString();
            std::string orig_time = orig["time"].asString();
            notif = "—— 撤回通知 ——\n"
                    "撤回者: " + operator_name + "\n"
                    "原发送者: " + orig_sender + "\n"
                    "发送时间: " + orig_time;
            // 原内容用代码块 fence 包裹防渲染（对齐 group_monitor.py）
            size_t max_bt = 0, bcount = 0;
            for (char ch : orig_content) {
                if (ch == '`') { bcount++; if (bcount > max_bt) max_bt = bcount; }
                else bcount = 0;
            }
            std::string fence = (max_bt >= 3) ? std::string(max_bt + 1, '`') : "```";
            notif += "\n原内容:\n" + fence + "原内容\n" + orig_content + "\n" + fence;

            // 图片被撤回：尝试补发原图（对齐 Python 自动补发）
            const JsonVal& mi = orig["media_info"];
            if (mi["type"].asString() == "image" && !mi["image_urls"].arr.empty()) {
                std::string url = mi["image_urls"].arr[0].asString();
                if (!url.empty()) {
                    bool ok = send_group_image(group_code, url,
                                               mi["image_uuid"].asString(),
                                               mi["image_size"].asInt(),
                                               mi["image_width"].asInt(),
                                               mi["image_height"].asInt());
                    std::cerr << "[Bot] 撤回图片补发: " << (ok ? "OK" : "FAIL") << "\n";
                }
            }
        } else {
            notif = "—— 撤回通知 ——\n撤回了消息\n原内容: [未找到已缓存的消息]";
        }
        bool ok = send_group_text(group_code, notif);
        std::cerr << "[Bot] 撤回通知发送: " << (ok ? "OK" : "FAIL") << "\n";
    }
}


// =====================================================================
//  大模型 API 调用
// =====================================================================

bool YuanbaoServer::bot_connect() {
#ifdef YUANBAO_NO_OPENSSL
    std::cerr << "[Bot] ========================================\n";
    std::cerr << "[Bot] YUANBAO_NO_OPENSSL 模式: WSS 不可用\n";
    std::cerr << "[Bot] Bot 连接功能需要 OpenSSL 支持\n";
    std::cerr << "[Bot] 请安装 OpenSSL 后重新编译:\n";
    std::cerr << "[Bot]   Linux:   sudo apt install libssl-dev\n";
    std::cerr << "[Bot]   macOS:   brew install openssl\n";
    std::cerr << "[Bot]   MSYS2:   pacman -S mingw-w64-x86_64-openssl\n";
    std::cerr << "[Bot]   MinGW:   下载 winlibs 带 OpenSSL 版本\n";
    std::cerr << "[Bot] 前端控制台和 HTTP API 仍然可用\n";
    std::cerr << "[Bot] ========================================\n";
    return false;
#else
    // ← 修复：若连接线程已在运行且未主动断开，直接复用，避免重复调用 /api/connect
    //   （页面刷新/重复点连接）时杀旧线程 → 重建 → 再杀的循环，该循环造成 Bot
    //   反复断线重连（SSL 错误 5）与高频查询，是卡顿的重要来源
    if (bot_running_.load()) return true;
    // 关键：线程可能已自行退出（异常/断线）但对象仍 joinable，
    // 此时直接赋值 std::thread 会触发 std::terminate() 整个进程崩溃。
    if (bot_ws_thread_.joinable()) bot_ws_thread_.join();
    bot_running_ = true;
    sync_sent_ = false;
    bot_ws_exited_ = false;
    bot_ws_thread_ = std::thread([this]() {
        // RAII：正常退出与异常退出都要置位，bot_disconnect 才能准确判断
        struct ExitGuard { YuanbaoServer* s; ~ExitGuard() { s->bot_ws_exited_ = true; } } eg{this};
        try {
        int retry = 0;
        while (bot_running_.load()) {
            sync_sent_ = false;  // 每次重试重置
            if (!bot_sign_token()) {
                std::cerr << "[Bot] 鉴权失败，等待重试...\n";
                std::this_thread::sleep_for(std::chrono::seconds(5));
                retry++;
                continue;
            }
            if (!bot_ws_connect()) {
                std::cerr << "[Bot] WebSocket 连接失败，等待重试...\n";
                std::this_thread::sleep_for(std::chrono::seconds(5));
                retry++;
                continue;
            }
            
            // 发送认证消息
            auto auth_frame = bot_ws_build_auth();
            std::cerr << "[Bot] 发送 Auth 帧, 长度=" << auth_frame.size() << "\n";
            std::cerr << "[Bot] Auth 帧 HEX(前100): ";
            for (size_t i = 0; i < std::min((size_t)100, auth_frame.size()); i++)
                fprintf(stderr, "%02x", auth_frame[i]);
            fprintf(stderr, "\n");
            if (!bot_ws_send_bytes(auth_frame)) {
                std::cerr << "[Bot] Auth 消息发送失败!\n";
                bot_connected_ = false;
                std::this_thread::sleep_for(std::chrono::seconds(2));
                retry++;
                continue;
            }
            std::cerr << "[Bot] Auth 消息已发送\n";
            
            // 标记已连接，进入接收循环（先不加 sync，测试连接稳定性）
            bot_connected_ = true;
            std::cerr << "[Bot] 进入消息接收循环...\n";
            bot_ws_recv_loop();
            
            // 接收循环退出 = 连接断开，尝试重连
            std::cerr << "[Bot] 连接断开，尝试重连...\n";
            bot_connected_ = false;
#ifndef YUANBAO_NO_OPENSSL
            if (bot_ws_ssl_) { SSL_shutdown(bot_ws_ssl_); SSL_free(bot_ws_ssl_); bot_ws_ssl_ = nullptr; }
            if (bot_ws_ssl_ctx_) { SSL_CTX_free(bot_ws_ssl_ctx_); bot_ws_ssl_ctx_ = nullptr; }
#endif
            if (bot_ws_fd_ >= 0) { close_socket(bot_ws_fd_); bot_ws_fd_ = -1; }
            retry++;
            // 指数退避重试（上限 60s），永不放弃，保证 Bot 断线后自动恢复
            // ← 修复：sleep 改为 200ms 小步循环并检查 bot_running_，
            //   使 bot_disconnect 能快速终止线程（避免切换 Bot 时卡死）
            int delay = (retry <= 5) ? (1 << (retry - 1)) : (retry > 20 ? 60 : 16);  // 1,2,4,8,16,16...60
            std::cerr << "[Bot] " << delay << "s 后重试 (第" << retry << "次)...\n";
            for (int s = 0; s < delay * 5; s++) {
                if (!bot_running_.load()) break;   // 断开请求：立即退出重连循环
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
            continue;
        }
        std::cerr << "[Bot] connect 线程退出\n";
        } catch (const std::exception& e) {
            std::cerr << "[Bot] connect 线程异常: " << e.what() << "\n";
        } catch (...) {
            std::cerr << "[Bot] connect 线程未知异常\n";
        }
    });
    return true;
#endif
}

void YuanbaoServer::bot_disconnect() {
    bot_running_ = false;
    // ← 修复：释放 SSL/socket 前用 bot_send_mu_ 锁保护。
    //   recv_loop 在 SSL_read 时持有该锁；若直接 SSL_free，
    //   旧线程访问已释放的 SSL 对象 → 崩溃/死锁（切换 Bot 卡死）。
    std::lock_guard<std::mutex> _lk(bot_send_mu_);
    // 关闭 socket，让 SSL_read/recv 立即返回错误
    if (bot_ws_fd_ >= 0) {
        close_socket(bot_ws_fd_);
        bot_ws_fd_ = -1;
    }
#ifndef YUANBAO_NO_OPENSSL
    if (bot_ws_ssl_) { SSL_free(bot_ws_ssl_); bot_ws_ssl_ = nullptr; }
    if (bot_ws_ssl_ctx_) { SSL_CTX_free(bot_ws_ssl_ctx_); bot_ws_ssl_ctx_ = nullptr; }
#endif
    // 等待线程真正退出（bot_running_=false + socket 关闭 → recv 立即返回），最多 2s。
    // 注意：不能用 joinable() 判断是否结束 —— 它在线程跑完后依然为 true，
    // 那样每次断开都会白等满 2 秒；且超时后 detach 会丢失句柄，令 stop() 无法 join。
    if (bot_ws_thread_.joinable()) {
        auto start = std::chrono::steady_clock::now();
        while (!bot_ws_exited_.load()) {
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(2)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        // 已退出就立即回收；未退出则保持 joinable，交给下次 connect / stop() 去 join
        if (bot_ws_exited_.load()) bot_ws_thread_.join();
    }
    bot_connected_ = false;
    client_token_.clear();
}

// ── 多 Bot ──
std::string YuanbaoServer::bot_name(int index) const {
    if (index < 0 || index >= (int)config_.bots.size()) return "";
    const BotEntry& be = config_.bots[index];
    if (!be.name.empty()) return be.name;
    return "Bot " + std::to_string(index + 1) + "(" + be.app_key.substr(0, 8) + "...)";
}

std::string YuanbaoServer::current_bot_name() const {
    return bot_name(current_bot_index_);
}

// 切换 Bot：终止旧连接 → 更新 config_ 凭证 → 始终自动连接新 Bot（后台线程）
bool YuanbaoServer::switch_bot(int index) {
    if (index < 0 || index >= bot_count()) return false;
    if (index == current_bot_index_) return true;  // 已在目标 Bot

    // ← 修改：无论切换前是否已连接，都先终止旧连接线程（确保旧凭证连接停止）。
    //   bot_disconnect 内部会置 bot_running_=false 并释放 socket/SSL。
    if (bot_running_.load()) bot_disconnect();

    // 载入目标 Bot 凭证（BOTS[index] 直接对应，BOTS[0] 即第一组）
    {
        const BotEntry& be = config_.bots[index];
        config_.app_key = be.app_key;
        config_.app_secret = be.app_secret;
        config_.yuanbao_id = be.yuanbao_id;
        config_.listen_groups = be.listen_groups;
    }

    current_bot_index_ = index;

    // 清空消息/成员缓存（不同 Bot 的数据隔离）
    {
        std::lock_guard<std::mutex> l(msg_mu_);
        msg_cache_.clear();
    }
    {
        std::lock_guard<std::mutex> l(members_mu_);
        members_cache_map_.clear();
        known_groups_.clear();
        groups_scanned_ = false;   // ← 强制重新扫描群（切换 Bot 后自动获取监听群）
    }

    // ← 修改：切换后始终自动连接（不管切换前是否已连接），后台线程执行，
    //   不阻塞桥响应；连接失败由 bot_connect 内部重试循环持续恢复，直到成功。
    if (!bot_connecting_.load()) {
        bot_connecting_ = true;
        spawn_bg([this]() { bot_connect(); bot_connecting_ = false; });
    }
    return true;
}

// =====================================================================
//  保存配置
// =====================================================================
void YuanbaoServer::save_config() {
    std::ostringstream o;
    o << "{\n"
      // ← 删除顶层 APP_KEY/APP_SECRET/YUANBAO_ID/LISTEN_GROUPS：由 BOTS 数组统一管理
      << "  \"API_DOMAIN\": " << json_quote(config_.api_domain) << ",\n"
      << "  \"WS_URL\": " << json_quote(config_.ws_url) << ",\n"
      << "  \"HEARTBEAT_INTERVAL\": " << config_.heartbeat_interval << ",\n"
      << "  \"FORWARD_MODE_ENABLED\": " << (forward_enabled_ ? "true" : "false") << ",\n"
      << "  \"FORWARD_AT_ONLY\": " << (forward_at_only_ ? "true" : "false") << ",\n"
      << "  \"FORWARD_AT_YUANBAO\": " << (forward_at_yuanbao_ ? "true" : "false") << ",\n"
      << "  \"MSG_LOG_ENABLED\": " << (config_.msg_log_enabled ? "true" : "false") << ",\n"
      << "  \"RECALL_MONITOR_ENABLED\": " << (config_.recall_monitor_enabled ? "true" : "false") << ",\n"
      << "  \"QQBOT_ENABLED\": " << (config_.qqbot.enabled ? "true" : "false") << ",\n"
      << "  \"QQBOT_APP_ID\": " << json_quote(config_.qqbot.app_id) << ",\n"
      << "  \"QQBOT_APP_SECRET\": " << json_quote(config_.qqbot.app_secret) << ",\n"
      << "  \"WEIXIN_BOT_TOKEN\": " << json_quote(config_.weixin.bot_token) << ",\n"
      << "  \"WEIXIN_BOT_ID\": " << json_quote(config_.weixin.ilink_bot_id) << ",\n"
      << "  \"WEIXIN_USER_ID\": " << json_quote(config_.weixin.ilink_user_id) << ",\n"
      << "  \"WEIXIN_BASEURL\": " << json_quote(config_.weixin.baseurl) << ",\n"
      << "  \"BOTS\": [\n";
    for (size_t i = 0; i < config_.bots.size(); i++) {
        const BotEntry& be = config_.bots[i];
        if (i) o << ",\n";
        // ← YUANBAO_ID / LISTEN_GROUPS 自动获取（鉴权回写 + 群同步），不落盘
        o << "    {\n"
          << "      \"NAME\": " << json_quote(be.name.empty() ? "Bot " + std::to_string(i + 1) : be.name) << ",\n"
          << "      \"APP_KEY\": " << json_quote(be.app_key) << ",\n"
          << "      \"APP_SECRET\": " << json_quote(be.app_secret) << "\n"
          << "    }";
    }
    o << "\n  ]\n}\n";
    std::ofstream f("config.json");
    if (!f.is_open()) {
        // 写失败必须可见：GUI 模式下 stdout/stderr 看不到，
        // 因此在 logs/ 下落一条诊断（历史上曾因文件被设为只读而静默失败）。
        std::cerr << "[Config] 写入 config.json 失败（只读 / 无权限 / 被占用）\n";
        std::ofstream lf("logs/save_config_error.log", std::ios::app);
        if (lf.is_open())
            lf << "[save_config] 无法写入 config.json（只读 / 无权限 / 被占用）\n";
        return;
    }
    f << o.str();
    f.flush();                     // 必须 close 之前 flush，才能正确判断写盘结果
    const bool write_ok = f.good();
    f.close();
    if (!write_ok)
        std::cerr << "[Config] config.json 写入过程出错（磁盘满 / 权限）\n";
}

// =====================================================================
//  多群列表持久化（重启后不丢失）
// =====================================================================
void YuanbaoServer::persist_known_groups() {
    std::lock_guard<std::mutex> l(members_mu_);
    std::ostringstream o;
    o << "{\"groups\":[";
    bool first = true;
    for (auto& kv : known_groups_) {
        if (!first) o << ",";
        first = false;
        o << "{\"group_code\":\"" << kv.first << "\",\"group_name\":"
          << json_quote(kv.second) << "}";
    }
    o << "]}";
    std::ofstream f("logs/known_groups.json");
    if (f.is_open()) { f << o.str(); f.close(); }
}

void YuanbaoServer::load_known_groups() {
    std::ifstream f("logs/known_groups.json");
    if (!f.is_open()) return;
    std::stringstream ss; ss << f.rdbuf();
    JsonVal v;
    if (!json_parse(ss.str(), v)) return;
    std::lock_guard<std::mutex> l(members_mu_);
    for (auto& g : v["groups"].arr) {
        std::string gc = g["group_code"].asString();
        if (gc.empty()) continue;
        auto it = known_groups_.find(gc);
        if (it == known_groups_.end()) {
            known_groups_[gc] = g["group_name"].asString();
        } else if (it->second.empty()) {
            it->second = g["group_name"].asString();
        }
    }
}

// 自动获取监听群：不依赖 config 硬编码。
// ← 修改：所有 Bot 始终监听其已加入的所有群。无论是否手动开关过，
//   每次扫描都把 known_groups_ 中所有群全量同步进监听列表，保证"一直保持监听"。
void YuanbaoServer::auto_listen_from_known() {
    bool modified = false;
    {
        std::lock_guard<std::mutex> l(members_mu_);
        for (auto& kv : known_groups_) {
            if (!config_.is_listening(kv.first)) {
                config_.listen_groups.push_back(kv.first);
                modified = true;
            }
        }
    }
    if (modified) save_config();
}

// =====================================================================
//  @全体成员 发送
// =====================================================================
bool YuanbaoServer::send_group_at_all(const std::string& group) {
    std::string text = "@\xE5\x85\xA8\xE4\xBD\x93\xE6\x88\x90\xE5\x91\x98"; // UTF-8 @全体成员
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body;
    bytes_append(body, proto::encode_string(1, body_msg_id));
    bytes_append(body, proto::encode_string(2, group));
    bytes_append(body, proto::encode_string(3, config_.yuanbao_id));
    bytes_append(body, proto::encode_string(4, ""));
    bytes_append(body, proto::encode_string(5, std::to_string((uint32_t)(std::chrono::steady_clock::now().time_since_epoch().count() % 4294967295))));
    // @全体消息需要特殊 at 标记
    Bytes at_elem;
    bytes_append(at_elem, proto::encode_string(1, "TIMTextElem"));
    Bytes at_content;
    bytes_append(at_content, proto::encode_string(1, text));
    bytes_append(at_content, proto::encode_string(2, "@all"));  // at 标记
    bytes_append(at_elem, proto::encode_message(2, at_content));
    bytes_append(body, proto::encode_message(6, at_elem));
    bytes_append(body, proto::encode_string(7, ""));
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    auto frame = proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
    return bot_ws_send_bytes(frame);
}

// =====================================================================
//  引用回复
// =====================================================================
bool YuanbaoServer::send_group_reply(const std::string& group, const std::string& text, const std::string& ref_msg_id,
                                     const std::string& at_user, const std::string& at_nick) {
    std::string body_msg_id = util::random_hex_id();
    std::string head_msg_id = util::random_hex_id();
    Bytes body = proto::encode_send_group_msg(body_msg_id, group, config_.yuanbao_id, text, ref_msg_id,
                                              at_user, at_nick);
    Bytes head = proto::encode_conn_head(0, "send_group_message", ++bot_seq_no_, head_msg_id, "yuanbao_openclaw_proxy");
    auto frame = proto::build_ws_frame(2, proto::encode_conn_msg(head, body));
    return bot_ws_send_bytes(frame);
}

// ← 补：按被引用消息 ID 从消息缓存构造引用信息（发送引用消息后记录用）。
//   前端未显式传 quote 时，据此从本地缓存恢复被引用消息的发送者/内容。
JsonVal YuanbaoServer::build_quote_from_cache(const std::string& ref_id) {
    JsonVal quote;
    if (ref_id.empty()) return quote;
    std::lock_guard<std::mutex> l(msg_mu_);
    for (auto& m : msg_cache_) {
        if (m["msg_id"].asString() != ref_id) continue;
        quote["msg_id"] = ref_id;
        std::string sn = m["sender_name"].asString();
        if (!sn.empty()) quote["sender_nickname"] = sn;
        std::string sid = m["sender_id"].asString();
        if (!sid.empty()) quote["sender_id"] = sid;
        std::string c = m["content"].asString();
        if (!c.empty()) quote["desc"] = c;
        break;
    }
    return quote;
}

// =====================================================================
//  消息缓存
// =====================================================================
void YuanbaoServer::cache_message(const JsonVal& msg) {
    std::lock_guard<std::mutex> l(msg_mu_);
    msg_cache_.push_back(msg);
    while (msg_cache_.size() > MAX_MSG_CACHE) msg_cache_.erase(msg_cache_.begin());
}


// =====================================================================
//  API 路由
// =====================================================================
HttpResponse YuanbaoServer::route_api(const HttpRequest& req) {
    const std::string& path = req.path;

    // 连接管理
    if (path == "/api/connect") {
        // ← 优化：异步连接。bot_connect 内部含 HTTP 签票 + DNS/TLS 握手，
        //   同步执行会阻塞桥线程（启动/连接卡住）。改为后台线程执行，
        //   立即返回"连接中"，结果由 /api/status 轮询反映。
        if (!bot_connecting_.load()) {
            bot_connecting_ = true;
            spawn_bg([this]() { bot_connect(); bot_connecting_ = false; });
        }
        std::string connResp = std::string("{\"ok\":true,\"connected\":") +
            (bot_connected_.load() ? "true" : "false") + ",\"connecting\":true}";
        return HttpResponse().json(connResp);
    }
    if (path == "/api/disconnect") {
        bot_disconnect();
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/bot_status") {
        std::ostringstream o;
        o << "{\"connected\":" << (bot_connected_.load() ? "true" : "false")
          << ",\"token\":\"" << (client_token_.empty() ? "" : client_token_.substr(0, 8) + "...")
          << "\",\"seq\":" << bot_seq_no_ << "}";
        return HttpResponse().json(o.str());
    }

    // ← 多 Bot：Bot 列表 + 切换
    if (path == "/api/bots") {
        std::ostringstream o;
        o << "{\"ok\":true,\"bots\":[";
        for (int i = 0; i < bot_count(); i++) {
            if (i) o << ",";
            o << "{\"index\":" << i
              << ",\"name\":" << json_quote(bot_name(i))
              << ",\"current\":" << (i == current_bot_index_ ? "true" : "false") << "}";
        }
        o << "],\"current\":" << current_bot_index_ << "}";
        return HttpResponse().json(o.str());
    }
    if (path == "/api/bot/switch") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            int idx = body["index"].asInt();
            bool was_connected = bot_is_connected();
            bool ok = switch_bot(idx);
            std::ostringstream o;
            o << "{\"ok\":" << (ok ? "true" : "false")
              << ",\"current\":" << current_bot_index_
              << ",\"name\":" << json_quote(current_bot_name())
              << ",\"connected\":" << (ok && was_connected && bot_is_connected() ? "true" : "false") << "}";
            return HttpResponse().json(o.str());
        }
        return HttpResponse().json("{\"ok\":false,\"error\":\"invalid params\"}");
    }

    // ← 修复：图片代理接口。resourceUrl（hunyuan.tencent.com/api/resource/download?resourceId=...）
    //   需要 X-Token 鉴权，浏览器 <img> 无法带该头 → 前端图片 404。
    //   由后端带 X-Token 拉取图片字节返回，前端 <img src="/api/image-proxy?resourceId=...">
    if (path == "/api/image-proxy") {
        std::string rid;
        auto rq = req.query_params.find("resourceId");
        if (rq != req.query_params.end()) rid = rq->second;
        if (rid.empty()) {
            // 兼容完整 url 参数
            auto uq = req.query_params.find("url");
            std::string u = (uq != req.query_params.end()) ? uq->second : "";
            size_t pos = u.find("resourceId=");
            if (pos != std::string::npos) {
                rid = u.substr(pos + 11);
                size_t amp = rid.find('&');
                if (amp != std::string::npos) rid = rid.substr(0, amp);
            }
        }
        if (rid.empty()) return HttpResponse().json("{\"error\":\"resourceId required\"}");
        // 解析 API 域名（host/port）
        std::string host = config_.api_domain, api_path;
        int port = 443;
        {
            std::string d = config_.api_domain;
            size_t sl = d.find("://");
            if (sl != std::string::npos) d = d.substr(sl + 3);
            size_t cl = d.find(':');
            if (cl != std::string::npos) { port = atoi(d.substr(cl + 1).c_str()); d = d.substr(0, cl); }
            size_t psl = d.find('/');
            if (psl != std::string::npos) d = d.substr(0, psl);
            host = d;
        }
        std::map<std::string, std::string> hd;
        hd["X-ID"] = config_.yuanbao_id;
        hd["X-Token"] = client_token_;
        hd["X-Source"] = "web";
        hd["X-AppVersion"] = "1.0.11";
        hd["X-OperationSystem"] = "linux";
        hd["X-Instance-Id"] = "99";
        hd["X-Bot-Version"] = "2026.3.22";
        std::string resp;
        // ← 修复：优先用上传时保存的 COS 凭证构造 GET 签名 URL（key 正确 = 我们上传的 location）。
        //   v1/download 返回的 realUrl key 与我们上传的不一致（NoSuchKey），不可用。
        int ret = -1;
        {
            std::lock_guard<std::mutex> l(members_mu_);
            if (!cos_upload_secret_key_.empty() && !cos_upload_location_.empty()
                && (cos_upload_expired_ == 0 || cos_upload_expired_ > (int64_t)(util::now_ms() / 1000))) {
                std::string cos_host = cos_upload_bucket_ + ".cos." + cos_upload_region_ + ".myqcloud.com";
                std::string sign_key = hmac_sha1_hex(cos_upload_secret_key_, cos_upload_key_time_);
                std::string http_string = "get\n" + cos_upload_location_ + "\n\nhost=" + cos_host + "\n";
                std::string sts = "sha1\n" + cos_upload_key_time_ + "\n" + sha1_hex(http_string) + "\n";
                std::string signature = hmac_sha1_hex(sign_key, sts);
                // ← 修复：签名参数放 Authorization 头（URL 不带 query），与上传一致。
                //   GET 请求 q-url-param-list 必须为空，URL 不能带签名 query 参数
                std::string authorization =
                    "q-sign-algorithm=sha1&q-ak=" + cos_upload_secret_id_ +
                    "&q-sign-time=" + cos_upload_key_time_ +
                    "&q-key-time=" + cos_upload_key_time_ +
                    "&q-header-list=host&q-url-param-list=" +
                    "&q-signature=" + signature;
                std::map<std::string, std::string> ch;
                ch["Authorization"] = authorization;
                if (!cos_upload_token_.empty()) ch["x-cos-security-token"] = cos_upload_token_;
                ret = https_request("GET", cos_host, 443, cos_upload_location_,
                                    "", "", ch, resp, 30000);
                if (ret != 0 || resp.empty()) ret = -1;
            }
        }
        // 兜底：v1/download（用于 _90 域 QQ 客户端图片）
        std::string dl;
        if (ret != 0) {
            ret = https_request("GET", host, port, "/api/resource/v1/download?resourceId=" + rid,
                                "", "", hd, dl, 30000);
        }
        if (ret == 0 && !dl.empty()) {
            JsonVal j;
            if (json_parse(dl, j)) {
                std::string real = j["realUrl"].asString();
                if (real.empty()) real = j["url"].asString();
                JsonVal dj = j["data"];
                if (real.empty() && !dj.empty()) {
                    real = dj["url"].asString();
                    if (real.empty()) real = dj["realUrl"].asString();
                }
                if (real.size() > 10) {
                    // 从 realUrl 解析 host/path 并拉取（COS 直链）
                    std::string real_host, real_path;
                    size_t sp = real.find("://");
                    if (sp != std::string::npos) {
                        std::string rest = real.substr(sp + 3);
                        size_t slash = rest.find('/');
                        real_host = (slash != std::string::npos) ? rest.substr(0, slash) : rest;
                        real_path = (slash != std::string::npos) ? rest.substr(slash) : "/";
                    }
                    if (!real_host.empty())
                        ret = https_request("GET", real_host, 443, real_path, "", "",
                                            {}, resp, 30000);
                }
            }
        }
        if (ret != 0 || resp.empty()) return HttpResponse().json("{\"error\":\"fetch failed\"}");
        HttpResponse res;
        res.status = 200;
        // 简单判断图片类型
        std::string ct = "image/jpeg";
        if (resp.size() >= 8 && (uint8_t)resp[0] == 0x89 && (uint8_t)resp[1] == 0x50) ct = "image/png";
        else if (resp.size() >= 3 && resp.compare(0, 3, "GIF") == 0) ct = "image/gif";
        res.headers["Content-Type"] = ct;
        res.headers["Cache-Control"] = "public, max-age=86400";  // 缓存1天
        res.body_bytes = Bytes(resp.begin(), resp.end());
        return res;
    }

    // 发送消息
    if (path == "/api/send") {
        // ← 修复：Bot 未连接时立即返回错误，避免触发 SSL_write 阻塞（可能长达 15s 超时，
        //   导致前端"卡死"）。必须保持桥响应快速。
        if (!bot_is_connected()) {
            return HttpResponse().json("{\"ok\":false,\"message\":\"Bot 未连接，请先点击连接\"}");
        }
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string text = body["text"].asString();
            std::string mode = body["mode"].asString();
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            std::string to = body["to"].asString().empty() ? body["target_id"].asString() : body["to"].asString();
            int count = body["count"].asInt(); if (count <= 0) count = 1;
            int interval = (int)(body["interval"].asDouble() * 1000); if (interval < 50) interval = 50;

            // ← 修复：有序片段模式（前端普通模式 @ 用 parts 数组），保持 @ 在输入时的原始位置
            if (body["parts"].arr.size() > 0) {
                std::vector<proto::SendPart> parts;
                for (auto& p : body["parts"].arr) {
                    proto::SendPart sp;
                    std::string pt = p["type"].asString();
                    if (pt == "at") {
                        sp.type = 1;
                        sp.user_id = p["user_id"].asString();
                        sp.display = p["display"].asString();
                    } else {
                        sp.text = p["text"].asString();
                    }
                    parts.push_back(sp);
                }
                bool hasAt = false;
                for (auto& sp : parts) if (sp.type == 1) { hasAt = true; break; }
                if (hasAt) {
                    if (count > 1) {
                        int sent_ok = 0;
                        for (int i = 0; i < count; i++) {
                            if (send_group_parts(group, parts)) sent_ok++;
                            if (i < count - 1) std::this_thread::sleep_for(std::chrono::milliseconds(interval));
                        }
                        return HttpResponse().json("{\"ok\":true,\"at\":true,\"spam\":true,\"count\":" + std::to_string(sent_ok) + "}");
                    }
                    bool ok = send_group_parts(group, parts);
                    return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + ",\"at\":true}");
                }
                // 无 @ 的纯文本片段：退化为普通群发（含刷屏）
                std::string ptext;
                for (auto& sp : parts) ptext += sp.text;
                if (!ptext.empty()) {
                    if (count > 1) {
                        flood_start(ptext, count, interval, 1, "random", group);
                        return HttpResponse().json("{\"ok\":true,\"spam\":true,\"count\":" + std::to_string(count) + "}");
                    }
                    bool ok = send_group_text(group, ptext);
                    return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + ",\"sent_to\":\"" + group + "\"}");
                }
                return HttpResponse().json("{\"error\":\"empty parts\"}");
            }

            // @ 某人模式（前端 at / atspam 传 at_user；不回退 target_id，避免拦截私聊模式）
            // 与 Python 版一致：@ 与私聊（send_c2c_message）为独立命令，target_id 仅用于 dm
            std::string at_user = body["at_user"].asString();
            if (at_user.empty()) at_user = body["user_id"].asString();
            if (!at_user.empty() && !group.empty()) {
                std::string at_nick = body["at_nickname"].asString();
                if (at_nick.empty()) at_nick = body["target_nick"].asString();
                // 支持 @ + 刷屏（循环调用 send_group_at，不经过文本变换引擎）
                if (mode.find("spam") != std::string::npos || count > 1) {
                    int sent_ok = 0;
                    for (int i = 0; i < count; i++) {
                        if (send_group_at(group, text, at_user, at_nick)) sent_ok++;
                        if (i < count - 1) std::this_thread::sleep_for(std::chrono::milliseconds(interval));
                    }
                    return HttpResponse().json("{\"ok\":true,\"at\":true,\"spam\":true,\"count\":" + std::to_string(sent_ok) + "}");
                }
                bool ok = send_group_at(group, text, at_user, at_nick);
                return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + ",\"at\":true}");
            }

            // DM / 私聊模式（含 dmspam 私聊刷屏）
            if ((mode == "dm" || mode == "dmspam") && !to.empty()) {
                if (mode == "dmspam" || count > 1) {
                    // 私聊刷屏：循环 send_c2c_text（与 Python 版 dmspam 一致）
                    int sent_ok = 0;
                    for (int i = 0; i < count; i++) {
                        if (send_c2c_text(to, text)) sent_ok++;
                        if (i < count - 1) std::this_thread::sleep_for(std::chrono::milliseconds(interval));
                    }
                    return HttpResponse().json("{\"ok\":true,\"dmspam\":true,\"count\":" + std::to_string(sent_ok) + "}");
                }
                bool ok = send_c2c_text(to, text);
                return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
            }
            // 刷屏模式
            if (mode.find("spam") != std::string::npos || count > 1) {
                flood_start(text, count, interval, 1, "random", group);
                return HttpResponse().json("{\"ok\":true,\"spam\":true,\"count\":" + std::to_string(count) + "}");
            }
            // 普通群发
            if (!group.empty()) {
                bool ok = send_group_text(group, text);
                return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + ",\"sent_to\":\"" + group + "\"}");
            }
            if (!to.empty()) {
                bool ok = send_c2c_text(to, text);
                return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
            }
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    if (path == "/api/send_sticker" || path == "/api/send-sticker") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string name = body["name"].asString();
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            std::string sid = stickers_.find_by_name(name);
            if (sid.empty()) return HttpResponse().json("{\"error\":\"sticker not found\"}");
            // 与 Python encode_tim_face_elem 一致：完整 6 字段 JSON
            std::ostringstream sj;
            sj << "{\"sticker_id\":\"" << sid << "\",\"package_id\":\"1003\""
               << ",\"width\":128,\"height\":128,\"formats\":\"png\""
               << ",\"name\":" << json_quote(name) << "}";
            std::string at_user = body["at_user"].asString();
            std::string at_nick = body["at_nickname"].asString();
            std::string text = body["text"].asString();
            // ← 补：贴纸刷屏（对齐前端 stickerCount / stickerInterval）
            int count = body["count"].asInt();
            if (count <= 0) count = 1;
            double interval = body["interval"].asDouble();
            if (interval < 0.01) interval = 0.1;
            if (count > 100) { count = 100; interval = std::max(interval, 0.5); }  // 安全上限
            // ← 修复：构建贴纸 media_info 供前端实时显示自己发送的贴纸
            JsonVal mi;
            mi["type"] = "sticker";
            mi["sticker_id"] = sid;
            mi["sticker_name"] = name;
            mi["package_id"] = "1003";
            std::string display_text = "[贴纸:" + name + "]";
            // ← 修复：带 @ 时记录补上 @ 前缀（与收到的 "@昵称 贴纸/文本" 格式一致）
            if (!at_user.empty()) {
                std::string at_display = at_nick.empty() ? at_user : at_nick;
                display_text = "@" + at_display + " " + display_text;
            }
            if (!text.empty()) display_text = display_text + " " + text;
            if (count == 1) {
                bool ok = send_group_sticker(group, sj.str(), at_user, at_nick, text);
                if (ok) record_sent_message(group, display_text, mi);
                return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
            }
            // 多次发送：后台线程按间隔循环（不阻塞 HTTP 响应）
            std::string sj_str = sj.str();
            spawn_bg([this, group, sj_str, at_user, at_nick, text, count, interval, display_text, mi]() {
                int sent_ok = 0;
                for (int i = 0; i < count && running_.load(); i++) {
                    if (send_group_sticker(group, sj_str, at_user, at_nick, text)) sent_ok++;
                    if (i + 1 < count) {
                        // 分片睡眠：关闭时立即退出，不必等完整个间隔
                        int remain = (int)(interval * 1000);
                        while (remain > 0 && running_.load()) {
                            int step = remain > 50 ? 50 : remain;
                            std::this_thread::sleep_for(std::chrono::milliseconds(step));
                            remain -= step;
                        }
                    }
                }
                if (sent_ok > 0) record_sent_message(group, display_text, mi);
            });
            return HttpResponse().json("{\"ok\":true,\"count\":" + std::to_string(count) + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    if (path == "/api/send_image" || path == "/api/send-image") {
        // 支持两种方式：multipart 文件上传（前端 FormData）或 JSON URL 发送
        auto ct_it = req.headers.find("Content-Type");
        std::string ct = (ct_it != req.headers.end()) ? ct_it->second : "";
        if (ct.find("multipart/form-data") != std::string::npos) {
            std::vector<util::MultipartPart> parts;
            if (util::parse_multipart(ct, req.body, parts)) {
                std::string file_data, file_name, group, at_user, at_nick;
                for (auto& p : parts) {
                    if (p.name == "file") { file_data = p.data; file_name = p.filename; }
                    else if (p.name == "group" || p.name == "group_code") group = p.data;
                    else if (p.name == "at_user") at_user = p.data;
                    else if (p.name == "at_nickname") at_nick = p.data;
                }
                if (file_data.empty()) return HttpResponse().json("{\"error\":\"no file\"}");
                if (group.empty()) group = config_.default_target();
                if (file_name.empty()) file_name = "image.png";
                std::string url, uuid;
                if (!upload_media(file_name, file_data, url, uuid))
                    return HttpResponse().json("{\"error\":\"upload failed\"}");
                // ← 修复：解析图片真实宽高（对齐 Python Image.open 获取宽高），
                //   w/h 传 0 会导致服务端无法正确生成图片，群里显示 404
                int img_w = 0, img_h = 0;
                util::parse_image_dimensions(file_data, img_w, img_h);
                bool ok = send_group_image(group, url, uuid, (int)file_data.size(), img_w, img_h, at_user, at_nick);
                // ← 修复：记录自己发送的图片消息（带 media_info），否则消息面板不显示
                if (ok) {
                    JsonVal mi;
                    mi["type"] = "image";
                    JsonVal urls; JsonVal uv; uv.v = url; urls.arr.push_back(uv);
                    mi["image_urls"] = urls;
                    mi["image_uuid"] = uuid;
                    mi["image_size"] = (int)file_data.size();
                    record_sent_message(group, "[图片]", mi);
                }
                return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
            }
            return HttpResponse().json("{\"error\":\"invalid multipart\"}");
        }
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string url = body["url"].asString();
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            std::string uuid = body["uuid"].asString();
            int size = body["size"].asInt();
            int w = body["width"].asInt();
            int h = body["height"].asInt();
            bool ok = send_group_image(group, url, uuid, size, w, h);
            return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }

    // 刷屏
    if (path == "/api/flood/start") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string id = flood_start(
                body["text"].asString().empty() ? "test" : body["text"].asString(),
                body["count"].asInt() > 0 ? body["count"].asInt() : 20,
                body["delay"].asInt() > 0 ? body["delay"].asInt() : 50,
                body["batch"].asInt() > 0 ? body["batch"].asInt() : 3,
                body["mode"].asString().empty() ? "random" : body["mode"].asString(),
                body["group_code"].asString().empty() ? (body["group"].asString().empty() ? config_.default_target() : body["group"].asString()) : body["group_code"].asString()
            );
            return HttpResponse().json("{\"id\":\"" + id + "\"}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    if (path == "/api/flood/cancel") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            flood_cancel(body["id"].asString());
            return HttpResponse().json("{\"ok\":true}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    if (path == "/api/flood/stats") return HttpResponse().json(flood_stats());
    if (path == "/api/flood/list") return HttpResponse().json(flood_engine_.list_tasks());

    // 消息（日志历史在前 + 最新缓存追加在后，对照 Python 版从存储读历史）
    if (path == "/api/messages") {
        int limit = 100;
        auto qit = req.query_params.find("limit");
        if (qit != req.query_params.end()) { int v = std::atoi(qit->second.c_str()); if (v > 0) limit = v; }
        if (limit > 500) limit = 500;

        // ← 修复：按群过滤。未传 group_code 时返回所有监听群消息
        //   （此前默认只返回主群，而主群可能无消息，导致"看不到别人消息"）
        std::string group_filter;
        auto git = req.query_params.find("group_code");
        if (git != req.query_params.end()) group_filter = git->second;
        // ← 补：按私聊对象过滤（c2c_user）——返回与该用户的全部私聊消息（发送+接收）
        std::string c2c_filter;
        auto cit = req.query_params.find("c2c_user");
        if (cit != req.query_params.end()) c2c_filter = cit->second;
        // 未指定群时允许的群集合 = 所有监听群；指定了群则仅该群
        std::set<std::string> allow_groups;
        if (group_filter.empty()) {
            // 加锁快照：bot 线程可能正在 push_back（扩容会让此处的迭代失效）
            std::lock_guard<std::mutex> l(members_mu_);
            for (auto& g : config_.listen_groups) allow_groups.insert(g);
            if (!config_.default_target().empty()) allow_groups.insert(config_.default_target());
        }

        // ← 性能优化：消息查询缓存。日志未新增（total_written 不变）时直接返回缓存，
        //   避免每次轮询都重读并 json_parse 全部日志文件（频繁调用时的最大耗时点）。
        //   仅当日志启用时使用（日志禁用时消息只存内存，无法用版本号判断失效）。
        if (msg_logger_.enabled.load()) {
            const uint64_t ver = msg_logger_.total_written.load();
            std::string cache_key = group_filter + "|" + c2c_filter + "|" + std::to_string(limit);
            std::lock_guard<std::mutex> lk(msg_cache_map_mu_);
            auto it = msg_cache_map_.find(cache_key);
            if (it != msg_cache_map_.end() && it->second.version == ver) {
                return HttpResponse().json(it->second.body);
            }
        }

        std::vector<JsonVal> all;
        std::set<std::string> seen_ids;

        // 先加载日志历史（旧消息在前），再追加最新缓存（后），取尾部即为最新
        std::vector<JsonVal> log_msgs;
        {
            std::vector<std::string> logfiles;
            DIR* d0 = opendir("logs");
            if (d0) {
                struct dirent* ent;
                while ((ent = readdir(d0))) {
                    std::string n = ent->d_name;
                    if (n.rfind("messages_", 0) == 0 && n.size() > 4 && n.compare(n.size() - 4, 4, ".log") == 0)
                        logfiles.push_back(n);
                }
                closedir(d0);
            }
            std::sort(logfiles.begin(), logfiles.end());
            for (auto& fn : logfiles) {
                std::ifstream f(std::string("logs/") + fn);
                std::string line;
                while (std::getline(f, line)) {
                    if (line.empty()) continue;
                    JsonVal v;
                    if (json_parse(line, v)) {
                        // ← 补：私聊过滤优先（c2c_user）——只返回与该用户的私聊消息
                        if (!c2c_filter.empty()) {
                            bool is_c2c = v["is_c2c"].asBool();
                            if (!is_c2c) continue;
                            std::string peer = v["c2c_peer"].asString();
                            std::string sender = v["sender_id"].asString();
                            // 收到的私聊：sender=c2c_peer；发出的私聊：sender=bot, c2c_peer=目标
                            bool from_peer = (sender == c2c_filter);
                            bool to_peer = (peer == c2c_filter);
                            if (!from_peer && !to_peer) continue;
                        } else {
                            // 群过滤：指定了 group_code 时仅匹配该群；未指定时只保留监听群消息
                            if (!group_filter.empty()) {
                                if (v["group_code"].asString() != group_filter) continue;
                            } else {
                                std::string gc = v["group_code"].asString();
                                if (!allow_groups.count(gc)) continue;
                            }
                        }
                        std::string id = v["msg_id"].asString();
                        if (!id.empty()) {
                            if (seen_ids.count(id)) continue;
                            seen_ids.insert(id);
                        }
                        // 兼容旧日志：timestamp → time（前端 renderMessages 读 m.time）
                        if (v["time"].asString().empty() && !v["timestamp"].asString().empty())
                            v["time"] = v["timestamp"].asString();
                        log_msgs.push_back(v);
                    }
                }
            }
            all.insert(all.end(), log_msgs.begin(), log_msgs.end());
        }

        // 追加内存缓存（最新消息），按 msg_id 去重
        {
            std::lock_guard<std::mutex> l(msg_mu_);
            for (auto& m : msg_cache_) {
                if (!c2c_filter.empty()) {
                    bool is_c2c = m["is_c2c"].asBool();
                    if (!is_c2c) continue;
                    std::string peer = m["c2c_peer"].asString();
                    std::string sender = m["sender_id"].asString();
                    bool from_peer = (sender == c2c_filter);
                    bool to_peer = (peer == c2c_filter);
                    if (!from_peer && !to_peer) continue;
                } else {
                    if (!group_filter.empty()) {
                        if (m["group_code"].asString() != group_filter) continue;
                    } else {
                        if (!allow_groups.count(m["group_code"].asString())) continue;
                    }
                }
                std::string id = m["msg_id"].asString();
                if (!id.empty()) {
                    if (seen_ids.count(id)) continue;
                    seen_ids.insert(id);
                }
                all.push_back(m);
            }
        }

        size_t start = all.size() > (size_t)limit ? all.size() - (size_t)limit : 0;
        std::ostringstream oss; oss << "{\"ok\":true,\"messages\":[";
        bool first = true;
        // ← 修复：为每条消息附加 list_index（在当前群完整列表中的绝对位置）。
        //   前端引用回复时回传该值，后端据此精确定位，杜绝"序号与后端 index 不一致"。
        for (size_t i = start; i < all.size(); i++) {
            if (!first) oss << ",";
            first = false;
            JsonVal out = all[i];
            out["list_index"] = (double)i;
            oss << json_compact(out);
        }
        oss << "]}";
        // ← 性能优化：写入缓存（日志未新增时下次直接返回）
        if (msg_logger_.enabled.load()) {
            std::string body = oss.str();
            std::string cache_key = group_filter + "|" + c2c_filter + "|" + std::to_string(limit);
            std::lock_guard<std::mutex> lk(msg_cache_map_mu_);
            MsgCacheEntry& ce = msg_cache_map_[cache_key];
            ce.version = msg_logger_.total_written.load();
            ce.body = body;
            ce.cache_size = all.size();
        }
        return HttpResponse().json(oss.str());
    }
    if (path == "/api/messages/clear") {
        std::lock_guard<std::mutex> l(msg_mu_);
        msg_cache_.clear();
        // ← 修复：同时清空待写队列与已写入的日志文件，
        //   避免重新加载时日志里的历史消息又被读回（"无法清空"）
        msg_logger_.clear_all();
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/messages/logs") {
        std::ostringstream oss; oss << "[";
        DIR* d = opendir("./logs");
        if (d) {
            struct dirent* ent;
            bool first = true;
            while ((ent = readdir(d))) {
                std::string n = ent->d_name;
                if (n.rfind("messages_", 0) == 0 && n.find(".log") != std::string::npos) {
                    if (!first) oss << ",";
                    first = false;
                    oss << "\"" << n << "\"";
                }
            }
            closedir(d);
        }
        oss << "]"; return HttpResponse().json(oss.str());
    }

    // 状态（字段对齐 Python 版 SpamSender 状态与前端 startStatusPolling 读取）
    if (path == "/api/status") {
        auto fs = flood_engine_.get_stats();
        std::ostringstream oss;
        oss << "{\"ok\":true"
            << ",\"connected\":" << (bot_connected_.load() ? "true" : "false")
            << ",\"bot_id\":\"" << config_.yuanbao_id << "\""
            << ",\"flood_active\":" << fs.active_tasks
            << ",\"flood_total_sent\":" << flood_total_sent_.load()
            << ",\"msg_cache\":" << msg_cache_.size()
            << ",\"msg_written\":" << msg_logger_.total_written.load()
            << ",\"logger_written\":" << msg_logger_.total_written.load()
            << ",\"forward_enabled\":" << (forward_enabled_ ? "true" : "false")
            << ",\"forward_mode_enabled\":" << (forward_enabled_ ? "true" : "false")
            << ",\"forward_at_only\":" << (forward_at_only_ ? "true" : "false")
            << ",\"forward_at_yuanbao\":" << (forward_at_yuanbao_ ? "true" : "false")
            << ",\"heartbeat_interval\":" << config_.heartbeat_interval
            << ",\"current_group\":\"" << config_.default_target() << "\""
            << ",\"msg_log_enabled\":" << (config_.msg_log_enabled ? "true" : "false")
            << ",\"recall_monitor_enabled\":" << (config_.recall_monitor_enabled ? "true" : "false")
            << "}";
        return HttpResponse().json(oss.str());
    }
    if (path == "/api/health")
        return HttpResponse().json("{\"status\":\"ok\",\"cpp\":true,\"version\":\"0.0.1\"}");

    // 贴纸列表
    if (path == "/api/stickers") {
        // 前端 loadStickers() 读取 r.stickers；每个贴纸附带 icon（本地 ico 图标 URL，无则空）
        std::ostringstream oss; oss << "{\"stickers\":[";
        bool first = true;
        for (auto& kv : stickers_.stickers) {
            if (!first) oss << ",";
            first = false;
            oss << "{\"name\":" << json_quote(kv.first)
                << ",\"id\":\"" << kv.second << "\"";
            std::string ifile = stickers_.icon_file(kv.first);
            if (!ifile.empty()) {
                oss << ",\"icon\":\"/api/sticker-icon?name=" << util::url_encode(kv.first) << "\"";
            } else {
                oss << ",\"icon\":\"\"";
            }
            oss << "}";
        }
        oss << "]}"; return HttpResponse().json(oss.str());
    }

    // 本地贴纸图标（按名称返回 ico 二进制，供前端 <img> 直接显示）
    if (path == "/api/sticker-icon") {
        auto qit = req.query_params.find("name");
        if (qit == req.query_params.end() || qit->second.empty())
            return HttpResponse().bad_request();
        std::string ifile = stickers_.icon_file(qit->second);
        if (ifile.empty()) return HttpResponse().not_found();
        std::string data;
        if (!util::read_file_utf8("ico/" + ifile, data) || data.empty())
            return HttpResponse().not_found();
        HttpResponse r;
        r.body = data;
        r.headers["Content-Type"] = "image/x-icon";
        r.headers["Cache-Control"] = "public, max-age=86400";
        return r;
    }

    // ── 转发模式 ──
    if (path == "/api/forward-mode/enable") {
        forward_enabled_ = true;
        JsonVal body; if (json_parse(req.body, body)) {
            forward_at_only_ = body["at_only"].asBool();
            forward_at_yuanbao_ = body["forward_at_yuanbao"].asBool();
        }
        return HttpResponse().json("{\"ok\":true,\"forward_enabled\":true}");
    }
    if (path == "/api/forward-mode/disable") {
        forward_enabled_ = false;
        return HttpResponse().json("{\"ok\":true,\"forward_enabled\":false}");
    }
    if (path == "/api/forward-mode/config") {
        // 前端 getForwardModeConfig() 使用 r.enabled / r.queue_length / r.forward_at_yuanbao / r.at_only
        std::ostringstream o;
        o << "{\"forward_enabled\":" << (forward_enabled_ ? "true" : "false")
          << ",\"enabled\":" << (forward_enabled_ ? "true" : "false")
          << ",\"at_only\":" << (forward_at_only_ ? "true" : "false")
          << ",\"forward_at_yuanbao\":" << (forward_at_yuanbao_ ? "true" : "false")
          << ",\"queue_length\":0}";
        return HttpResponse().json(o.str());
    }
    if (path == "/api/forward-mode/queue") {
        return HttpResponse().json("{\"queue\":[],\"count\":0}");
    }
    if (path == "/api/forward-mode/clear-queue") {
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/forward-mode/toggle-at-yuanbao") {
        forward_at_yuanbao_ = !forward_at_yuanbao_;
        std::ostringstream o;
        o << "{\"ok\":true,\"forward_at_yuanbao\":" << (forward_at_yuanbao_ ? "true" : "false") << "}";
        return HttpResponse().json(o.str());
    }

    // ── 发送增强 ──
    if (path == "/api/send-reply") {
        // ← 修复：Bot 未连接时立即返回错误，避免 SSL_write 阻塞导致前端卡死
        if (!bot_is_connected()) {
            return HttpResponse().json("{\"ok\":false,\"message\":\"Bot 未连接，请先点击连接\"}");
        }
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string text = body["text"].asString();
            // ← 修复：兼容 api() 统一注入的 group_code，回复也发到当前查看的群
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            std::string ref_id = body["ref_msg_id"].asString();
            // 前端可能只传 index（消息序号）：从「当前群」消息缓存查对应 msg_id。
            // ← 修复：原先直接索引全局 msg_cache_[idx]，多群监听时序号与前端
            //   （按群过滤的日志+缓存合并列表）错位。现按与 /api/messages 相同
            //   的顺序（日志在前 + 缓存追加在后、按群过滤、去重）重建列表再索引。
            //   前端优先回传 list_index（/api/messages 返回的完整列表绝对位置），
            //   该值与下面重建的列表一一对应，彻底杜绝序号错位。
            if (ref_id.empty()) {
                int idx = body.obj.count("list_index") ? body["list_index"].asInt() : body["index"].asInt();
                if (idx >= 0) {
                    std::vector<JsonVal> log_msgs;
                    std::set<std::string> seen_ids;
                    DIR* d0 = opendir("logs");
                    if (d0) {
                        struct dirent* ent;
                        std::vector<std::string> logfiles;
                        while ((ent = readdir(d0))) {
                            std::string n = ent->d_name;
                            if (n.rfind("messages_", 0) == 0 && n.size() > 4
                                && n.compare(n.size() - 4, 4, ".log") == 0)
                                logfiles.push_back(n);
                        }
                        closedir(d0);
                        std::sort(logfiles.begin(), logfiles.end());
                        for (auto& fn : logfiles) {
                            std::ifstream f(std::string("logs/") + fn);
                            std::string line;
                            while (std::getline(f, line)) {
                                if (line.empty()) continue;
                                JsonVal v;
                                if (json_parse(line, v)) {
                                    if (!group.empty() && v["group_code"].asString() != group) continue;
                                    std::string id = v["msg_id"].asString();
                                    if (!id.empty()) {
                                        if (seen_ids.count(id)) continue;
                                        seen_ids.insert(id);
                                    }
                                    log_msgs.push_back(v);
                                }
                            }
                        }
                    }
                    // 与 /api/messages 相同的组合：日志在前 + 缓存追加在后（去重）
                    std::vector<JsonVal> combined = log_msgs;
                    {
                        std::lock_guard<std::mutex> l(msg_mu_);
                        for (auto& m : msg_cache_) {
                            if (!group.empty() && m["group_code"].asString() != group) continue;
                            std::string id = m["msg_id"].asString();
                            if (!id.empty()) {
                                if (seen_ids.count(id)) continue;
                                seen_ids.insert(id);
                            }
                            combined.push_back(m);
                        }
                    }
                    if ((size_t)idx < combined.size())
                        ref_id = combined[idx]["msg_id"].asString();
                }
            }
            std::string at_user = body["at_user"].asString();
            std::string at_nick = body["at_nickname"].asString();
            bool ok = send_group_reply(group, text, ref_id, at_user, at_nick);
            // ← 修复：发送成功后主动记录，否则自己发的引用消息不显示。
            //   quote 优先用前端传来的被引用消息信息；缺失时从缓存按 ref_id 兜底查找。
            if (ok) {
                JsonVal quote = body["quote"];
                if (quote.obj.empty() && !ref_id.empty())
                    quote = build_quote_from_cache(ref_id);
                JsonVal empty_mi;
                record_sent_message(group, text, empty_mi, quote);
            }
            return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    if (path == "/api/send/at-all") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            bool ok = send_group_at_all(group);
            std::ostringstream o;
            o << "{\"ok\":" << (ok ? "true" : "false")
              << ",\"message\":" << json_quote(ok ? "@全体已发送" : "发送 @全体 失败")
              << ",\"code\":\"" << (ok ? "OK" : "FAILED") << "\"}";
            return HttpResponse().json(o.str());
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }

    // ── 群聊/成员 ──
    if (path == "/api/groups") {
        // 前端 loadGroups() 使用 g.group_code / g.group_name
        // ← 修复：返回所有已发现群（PUSH 实时收集 + 持久文件/历史日志恢复）
        if (!groups_scanned_) {
            load_known_groups();   // ← 先恢复持久化的群列表
            std::set<std::string> codes;
            DIR* d0 = opendir("logs");
            if (d0) {
                struct dirent* ent;
                while ((ent = readdir(d0))) {
                    std::string n = ent->d_name;
                    if (n.rfind("messages_", 0) == 0 && n.size() > 4
                        && n.compare(n.size() - 4, 4, ".log") == 0) {
                        std::ifstream f(std::string("logs/") + n);
                        std::string line;
                        while (std::getline(f, line)) {
                            if (line.empty()) continue;
                            JsonVal v;
                            if (json_parse(line, v)) {
                                std::string gc = v["group_code"].asString();
                                if (!gc.empty()) codes.insert(gc);
                            }
                        }
                    }
                }
                closedir(d0);
            }
            {
                std::lock_guard<std::mutex> l(members_mu_);
                for (auto& c : codes) if (!known_groups_.count(c)) known_groups_[c] = "";
                groups_scanned_ = true;
            }
            // 自动获取监听群：listen_groups 为空时全量同步所有已发现群（不硬编码）
            // ← 修复：必须在锁作用域外调用（其内部会再次获取 members_mu_，
            //   std::mutex 不可重入，原代码导致同一线程自死锁，/api/groups 永久挂起）
            auto_listen_from_known();
        }
        // 组装群列表：默认目标群（监听列表第一项）置顶，其余按群号排序
        std::vector<std::pair<std::string, std::string>> groups;
        {
            std::lock_guard<std::mutex> l(members_mu_);
            std::string main_name;
            auto mit = known_groups_.find(config_.default_target());
            if (mit != known_groups_.end()) main_name = mit->second;
            if (main_name.empty()) {
                auto eit = members_cache_map_.find(config_.default_target());
                if (eit != members_cache_map_.end()) main_name = eit->second.group_name;
            }
            if (main_name.empty()) main_name = members_group_name_;
            // 无监听群时 default_target() 为空，不加入空群项
            if (!config_.default_target().empty())
                groups.push_back({config_.default_target(), main_name});
            for (auto& kv : known_groups_) {
                if (kv.first == config_.default_target()) continue;
                groups.push_back(kv);
            }
        }
        // 未获取到群名的群逐个查询（默认目标群优先，串行等待；已缓存的直接跳过）
        // 每个查询登记 msg_id -> group，响应按 msg_id 精确回写，多请求并发也不张冠李戴
        if (bot_connected_.load()) {
            for (auto& g : groups) {
                if (!g.second.empty()) continue;
                std::string qid = util::random_hex_id();
                {
                    std::lock_guard<std::mutex> l(members_mu_);
                    group_info_response_ = false;
                    pending_query_groups_[qid] = g.first;
                }
                if (!bot_ws_send_bytes(bot_ws_build_query_group_info_msg(g.first, qid))) {
                    std::lock_guard<std::mutex> l(members_mu_);
                    pending_query_groups_.erase(qid);
                    continue;
                }
                std::unique_lock<std::mutex> l(members_mu_);
                members_cv_.wait_for(l, std::chrono::milliseconds(1200),
                                     [this]{ return group_info_response_ || !bot_connected_.load(); });
                // 超时未响应时也要清理登记，否则每次超时都残留一条 → map 无限增长。
                // （已响应的情况由响应处理分支 erase 过，这里再 erase 是幂等的）
                pending_query_groups_.erase(qid);
                // 注意：此处仍在上面 unique_lock 的作用域内（wait_for 返回后锁仍持有），
                // 不能再加一次 members_mu_ —— std::mutex 不可重入，会自死锁。
                auto it = known_groups_.find(g.first);
                if (it != known_groups_.end() && !it->second.empty()) g.second = it->second;
            }
        }
        // 未获取到群名时显示群号，绝不使用占位名
        // 先加锁快照监听列表：bot 线程会并发 push_back，直接迭代/读取有扩容竞争
        std::vector<std::string> listen_snapshot;
        std::string cur_group;
        {
            std::lock_guard<std::mutex> l(members_mu_);
            listen_snapshot = config_.listen_groups;
            cur_group = config_.default_target();
        }
        auto in_listen = [&listen_snapshot](const std::string& g) {
            for (const auto& x : listen_snapshot) if (x == g) return true;
            return false;
        };
        std::ostringstream o;
        o << "{\"groups\":[";
        bool first = true;
        for (auto& g : groups) {
            if (!first) o << ",";
            first = false;
            o << "{\"group_code\":\"" << g.first << "\",\"group_name\":"
              << json_quote(g.second.empty() ? g.first : g.second)
              << ",\"listening\":" << (in_listen(g.first) ? "true" : "false")
              << ",\"message_count\":0,\"last_message\":\"\"}";
        }
        o << "],\"current_group\":\"" << cur_group << "\",\"listen_groups\":[";
        first = true;
        for (auto& g : listen_snapshot) {
            if (!first) o << ",";
            first = false;
            o << "\"" << g << "\"";
        }
        o << "]}";
        return HttpResponse().json(o.str());
    }
    if (path == "/api/groups/switch") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string code = body["group_code"].asString();
            if (code.empty()) return HttpResponse().json("{\"error\":\"group_code required\"}");
            // ← 主群概念已移除：current_group 固定为监听列表第一项，切换群仅作前端查看状态；
            //   这里清除旧群信息缓存，使成员/群信息下次查询重新获取
            save_config();
            // ← 修复：切换查看的群后清除该群缓存（群名/群主/成员），下次查询重新获取；
            //   其他群的缓存保留，避免无谓重查
            {
                std::lock_guard<std::mutex> l(members_mu_);
                members_cache_map_.erase(code);
                if (code == config_.default_target()) {
                    members_group_name_.clear();
                    members_owner_id_.clear();
                }
            }
            return HttpResponse().json("{\"ok\":true}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    if (path == "/api/groups/listen") {
        // 多群监听开关：{ group_code, listen:true/false }
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string code = body["group_code"].asString();
            bool listen = (body["listen"].is_bool() && body["listen"].asBool())
                          || (!body["listen"].is_bool() && body["listen"].asString() == "true");
            if (code.empty()) return HttpResponse().json("{\"error\":\"group_code required\"}");
            {
                // 与 bot 线程的 push_back 互斥，避免扩容/迭代竞争
                std::lock_guard<std::mutex> l(members_mu_);
                auto it = std::find(config_.listen_groups.begin(), config_.listen_groups.end(), code);
                bool currently = it != config_.listen_groups.end();
                if (listen && !currently) {
                    config_.listen_groups.push_back(code);
                } else if (!listen && currently) {
                    // ← 主群概念已移除：任何群都可取消监听
                    config_.listen_groups.erase(it);
                }
            }
            save_config();
            return HttpResponse().json("{\"ok\":true,\"listening\":" + std::string(listen ? "true" : "false") + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    if (path == "/api/members") {
        // 前端 loadMembers() 读取 r.ok / r.members[].user_id,nick_name / r.group_owner_user_id
        if (!bot_connected_.load()) {
            return HttpResponse().json("{\"ok\":false,\"message\":\"Bot 未连接，请先连接\"}");
        }
        // ← 修复：支持按群查询成员（group_code 参数），切换派后成员随群刷新；
        //   未指定时回退默认目标群
        std::string target_group = config_.default_target();
        auto mq = req.query_params.find("group_code");
        if (mq != req.query_params.end() && !mq->second.empty()) target_group = mq->second;
        // ← 修复：成员列表按群缓存（7s）。前端每 5 秒轮询 loadMembers()，每次都重新向 Bot
        //   查询群信息+成员列表（阻塞 3s+3s 等待响应），造成请求风暴与卡顿。
        //   7 秒内同群复用缓存，避免高频轮询打满 Bot 通道；缓存按群区分不串群。
        {
            std::lock_guard<std::mutex> l(members_mu_);
            auto it = members_cache_map_.find(target_group);
            if (it != members_cache_map_.end()
                && !it->second.members.empty()
                && util::now_ms() - it->second.fetched_at < 7000) {
                auto& entry = it->second;
                std::ostringstream o;
                o << "{\"ok\":true,\"cached\":true,\"members\":[";
                bool first = true;
                for (auto& m : entry.members) {
                    if (!first) o << ",";
                    first = false;
                    o << "{\"user_id\":\"" << m.first << "\",\"nick_name\":"
                      << json_quote(m.second.empty() ? m.first : m.second) << "}";
                }
                o << "],\"total\":" << entry.members.size()
                  << ",\"group_owner_user_id\":\"" << entry.owner_id << "\"}";
                return HttpResponse().json(o.str());
            }
        }
        // 查询流程串行化：多个 HTTP 请求（loadMembers/loadGroups 轮询、切换群）同时
        // 操作 group_info_response_/members_response_ 标志会导致响应张冠李戴、超时返回空。
        // ← 修复：用 try_lock 非阻塞获取。若另一个成员查询（含发送 @ 消息后的 loadMembers）
        //   正在进行中，不排队等待（避免 3s+3s 阻塞让前端像"卡死"），直接回退已有缓存。
        {
            std::unique_lock<std::mutex> qlock(members_query_mu_, std::try_to_lock);
            if (!qlock.owns_lock()) {
                std::lock_guard<std::mutex> l(members_mu_);
                auto it = members_cache_map_.find(target_group);
                if (it != members_cache_map_.end() && !it->second.members.empty()) {
                    auto& entry = it->second;
                    std::ostringstream o;
                    o << "{\"ok\":true,\"cached\":true,\"stale\":true,\"members\":[";
                    bool first = true;
                    for (auto& m : entry.members) {
                        if (!first) o << ",";
                        first = false;
                        o << "{\"user_id\":\"" << m.first << "\",\"nick_name\":"
                          << json_quote(m.second.empty() ? m.first : m.second) << "}";
                    }
                    o << "],\"total\":" << entry.members.size()
                      << ",\"group_owner_user_id\":\"" << entry.owner_id << "\"}";
                    return HttpResponse().json(o.str());
                }
                return HttpResponse().json("{\"ok\":false,\"message\":\"成员查询进行中，请稍后\"}");
            }
            // 查询主体继续用 qlock（随作用域结束释放）：记录该群旧缓存后执行查询
            std::lock_guard<std::mutex> l(members_mu_);
            members_request_group_ = target_group;
        }
        std::string qid = util::random_hex_id();   // 群信息查询关联 ID
        // 1) 查询群信息以获取群主 user_id（登记 msg_id，响应按 msg_id 精确关联目标群）
        {
            std::lock_guard<std::mutex> l(members_mu_);
            group_info_response_ = false;
            pending_query_groups_[qid] = target_group;
        }
        if (!bot_ws_send_bytes(bot_ws_build_query_group_info_msg(target_group, qid))) {
            std::lock_guard<std::mutex> l(members_mu_);
            pending_query_groups_.erase(qid);
            return HttpResponse().json("{\"ok\":false,\"message\":\"群信息请求发送失败\"}");
        }
        {
            std::unique_lock<std::mutex> l(members_mu_);
            members_cv_.wait_for(l, std::chrono::seconds(3), [this]{ return group_info_response_ || !bot_connected_.load(); });
            pending_query_groups_.erase(qid);   // 超时也要清理，避免登记无限增长
        }
        // 等待期间 Bot 已断开：立即返回，避免 HTTP 请求挂起导致前端一直转圈
        if (!bot_connected_.load())
            return HttpResponse().json("{\"ok\":false,\"message\":\"Bot 连接已断开\"}");
        // 2) 查询成员列表
        {
            std::lock_guard<std::mutex> l(members_mu_);
            members_response_ = false;
        }
        if (!bot_ws_send_bytes(bot_ws_build_get_members_msg(target_group)))
            return HttpResponse().json("{\"ok\":false,\"message\":\"成员请求发送失败\"}");
        {
            std::unique_lock<std::mutex> l(members_mu_);
            members_cv_.wait_for(l, std::chrono::seconds(3), [this]{ return members_response_ || !bot_connected_.load(); });
        }
        // 3) 组装返回：优先返回本次成功查询的缓存；查询超时（响应标志未置位）时回退旧缓存
        {
            std::lock_guard<std::mutex> l(members_mu_);
            auto it = members_cache_map_.find(target_group);
            const auto* entry = (it != members_cache_map_.end()) ? &it->second : nullptr;
            std::ostringstream o;
            bool fresh = members_response_;
            o << "{\"ok\":true,\"cached\":" << (fresh ? "false" : "true")
              << ",\"stale\":" << (fresh ? "false" : "true") << ",\"members\":[";
            bool first = true;
            if (entry) {
                for (auto& m : entry->members) {
                    if (!first) o << ",";
                    first = false;
                    o << "{\"user_id\":\"" << m.first << "\",\"nick_name\":"
                      << json_quote(m.second.empty() ? m.first : m.second) << "}";
                }
                o << "],\"total\":" << entry->members.size()
                  << ",\"group_owner_user_id\":\"" << entry->owner_id << "\"}";
            } else {
                o << "],\"total\":0,\"group_owner_user_id\":\"\"}";
            }
            return HttpResponse().json(o.str());
        }
    }

    // ── 心跳 ──
    if (path == "/api/heartbeat") {
        // 前端 checkHeartbeat() 使用 r.ok / r.connected
        std::ostringstream o;
        o << "{\"ok\":true,\"connected\":" << (bot_connected_.load() ? "true" : "false")
          << ",\"interval\":" << config_.heartbeat_interval
          << ",\"last\":" << last_heartbeat_.load() << "}";
        return HttpResponse().json(o.str());
    }
    if (path == "/api/heartbeat/interval") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            config_.heartbeat_interval = body["interval"].asInt();
            if (config_.heartbeat_interval < 5) config_.heartbeat_interval = 5;
            return HttpResponse().json("{\"ok\":true,\"interval\":" + std::to_string(config_.heartbeat_interval) + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }

    // ── 设置 ──
    if (path == "/api/settings" && req.method == "GET") {
        // 前端 loadSettings() 使用的字段：heartbeat_interval、
        // forward_mode_enabled/forward_at_only/forward_at_yuanbao、msg_log_enabled、凭证
        std::ostringstream o;
        o << "{\"default_group\":\"" << config_.default_target() << "\","
          << "\"group_code\":\"" << config_.default_target() << "\","
          << "\"heartbeat_interval\":" << config_.heartbeat_interval << ","
          << "\"forward_enabled\":" << (forward_enabled_ ? "true" : "false") << ","
          << "\"forward_mode_enabled\":" << (forward_enabled_ ? "true" : "false") << ","
          << "\"forward_at_only\":" << (forward_at_only_ ? "true" : "false") << ","
          << "\"forward_at_yuanbao\":" << (forward_at_yuanbao_ ? "true" : "false") << ","
          << "\"msg_log_enabled\":" << (config_.msg_log_enabled ? "true" : "false")
          << ",\"recall_monitor_enabled\":" << (config_.recall_monitor_enabled ? "true" : "false")
          // 元宝凭证：app_key 完整返回（公开标识）；app_secret 仅返回是否已配置，
          // 不返回明文（敏感凭证，防止泄露）。前端留空则不修改。
          << ",\"app_key\":\"" << config_.app_key << "\""
          << ",\"app_secret_set\":" << (config_.app_secret.empty() ? "false" : "true")
          << ",\"config_path\":" << json_quote(config_.config_path) << "}";
        return HttpResponse().json(o.str());
    }
    if (path == "/api/settings" && req.method == "POST") {
        // 前端 saveSettings() 发送：heartbeat_interval/
        // forward_mode_enabled/forward_at_only/forward_at_yuanbao/msg_log_enabled
        JsonVal body;
        if (json_parse(req.body, body)) {
            // ← 主群概念已移除：不再接受 default_group/group_code，默认目标群由监听列表第一项决定
            if (body.obj.count("heartbeat_interval") > 0)
                config_.heartbeat_interval = body["heartbeat_interval"].asInt();
            if (body.obj.count("forward_mode_enabled") > 0)
                forward_enabled_ = body["forward_mode_enabled"].asBool();
            if (body.obj.count("forward_at_only") > 0)
                forward_at_only_ = body["forward_at_only"].asBool();
            if (body.obj.count("forward_at_yuanbao") > 0)
                forward_at_yuanbao_ = body["forward_at_yuanbao"].asBool();
            if (body.obj.count("msg_log_enabled") > 0) {
                config_.msg_log_enabled = body["msg_log_enabled"].asBool();
                msg_logger_.enabled = config_.msg_log_enabled;
            }
            if (body.obj.count("recall_monitor_enabled") > 0)
                config_.recall_monitor_enabled = body["recall_monitor_enabled"].asBool();
            // ── 元宝凭证：非空才更新（留空表示不修改）──
            // ← 多 Bot：同时同步到 BOTS 数组的当前 Bot 条目（配置由 BOTS 统一管理）
            bool creds_changed = false;
            std::string nk = body["app_key"].asString();
            std::string ns = body["app_secret"].asString();
            if (!nk.empty() && nk != config_.app_key) { config_.app_key = nk; creds_changed = true; }
            if (!ns.empty() && ns != config_.app_secret) { config_.app_secret = ns; creds_changed = true; }
            if (creds_changed && current_bot_index_ >= 0
                && current_bot_index_ < (int)config_.bots.size()) {
                BotEntry& cur = config_.bots[current_bot_index_];
                if (!nk.empty()) cur.app_key = nk;
                if (!ns.empty()) cur.app_secret = ns;
            }
            save_config();
            // 凭证变更后旧签名失效：清空 token/连接，前端会提示重新连接
            if (creds_changed) {
                client_token_.clear();
                if (bot_connected_.load()) {
                    bot_disconnect();
                    std::cout << "[Config] APP_KEY/APP_SECRET 已更新，连接已断开，请重新连接\n";
                }
            }
            return HttpResponse().json("{\"ok\":true}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }

    // ── 消息日志管理 ──
    if (path == "/api/msg-log/stats") {
        std::ostringstream o;
        o << "{\"ok\":true"
          << ",\"today_written\":" << msg_logger_.total_written.load()
          << ",\"pending\":" << msg_logger_.pending_count()
          << ",\"today_jsonl_size\":" << msg_logger_.today_jsonl_size()
          << ",\"today_txt_size\":" << msg_logger_.today_txt_size()
          << ",\"total_size\":" << msg_logger_.total_size()
          << ",\"enabled\":true}";
        return HttpResponse().json(o.str());
    }
    if (path == "/api/msg-log/enable") {
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/msg-log/disable") {
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/msg-log/toggle") {
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/msg-log/files") {
        // 前端 loadLoggerFiles() 读取 r.ok / r.files[].name,size,mtime
        std::ostringstream oss; oss << "{\"ok\":true,\"files\":[";
        DIR* d = opendir("./logs");
        if (d) {
            struct dirent* ent;
            bool first = true;
            while ((ent = readdir(d))) {
                std::string n = ent->d_name;
                if (n.rfind("messages_", 0) == 0) {
                    if (!first) oss << ",";
                    first = false;
                    int64_t sz = msglog_file_size(std::string("./logs/") + n);
                    oss << "{\"name\":\"" << n << "\",\"size\":" << sz << ",\"mtime\":\"\"}";
                }
            }
            closedir(d);
        }
        oss << "]}"; return HttpResponse().json(oss.str());
    }
    if (path == "/api/msg-log/recent") {
        // 前端 loadLoggerPreview() 读取 r.ok / r.lines
        return HttpResponse().json("{\"ok\":true,\"lines\":[]}");
    }
    if (path == "/api/msg-log/download") {
        return HttpResponse().json("{\"url\":\"/api/messages/logs\"}");
    }
    if (path == "/api/msg-log/clear-today") {
        return HttpResponse().json("{\"ok\":true}");
    }

    // ── 发送文件 ──
    if (path == "/api/send-file" || path == "/api/send_file") {
        // 支持两种方式：multipart 文件上传（前端 FormData）或 JSON URL 发送
        auto ct_it = req.headers.find("Content-Type");
        std::string ct = (ct_it != req.headers.end()) ? ct_it->second : "";
        if (ct.find("multipart/form-data") != std::string::npos) {
            std::vector<util::MultipartPart> parts;
            if (util::parse_multipart(ct, req.body, parts)) {
                std::string file_data, file_name, group, at_user, at_nick;
                for (auto& p : parts) {
                    if (p.name == "file") { file_data = p.data; file_name = p.filename; }
                    else if (p.name == "group" || p.name == "group_code") group = p.data;
                    else if (p.name == "at_user") at_user = p.data;
                    else if (p.name == "at_nickname") at_nick = p.data;
                }
                if (file_data.empty()) return HttpResponse().json("{\"error\":\"no file\"}");
                if (group.empty()) group = config_.default_target();
                if (file_name.empty()) file_name = "file.bin";
                std::string url, uuid;
                if (!upload_media(file_name, file_data, url, uuid))
                    return HttpResponse().json("{\"error\":\"upload failed\"}");
                bool ok = send_group_file(group, url, file_name, uuid, (int)file_data.size(), at_user, at_nick);
                // ← 修复：记录自己发送的文件消息（带 media_info），否则消息面板不显示
                if (ok) {
                    JsonVal mi;
                    mi["type"] = "file";
                    mi["file_url"] = url;
                    mi["file_name"] = file_name;
                    mi["file_uuid"] = uuid;
                    mi["file_size"] = (int)file_data.size();
                    record_sent_message(group, "[文件:" + file_name + "]", mi);
                }
                return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
            }
            return HttpResponse().json("{\"error\":\"invalid multipart\"}");
        }
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string url = body["url"].asString();
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            std::string file_name = body["file_name"].asString();
            if (file_name.empty()) file_name = body["name"].asString();
            std::string uuid = body["uuid"].asString();
            int file_size = body["size"].asInt();
            bool ok = send_group_file(group, url, file_name, uuid, file_size);
            return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    // ── @ 某人 ──
    if (path == "/api/send-at" || path == "/api/send_at") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string text = body["text"].asString();
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            std::string user_id = body["user_id"].asString();
            if (user_id.empty()) user_id = body["at_user_id"].asString();
            if (user_id.empty()) user_id = body["target_id"].asString();
            std::string display_name = body["nickname"].asString();
            if (display_name.empty()) display_name = body["at_nickname"].asString();
            bool ok = send_group_at(group, text, user_id, display_name);
            return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false") + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }
    // ── 批量 @ 多人 ──
    if (path == "/api/send-multi-at" || path == "/api/send_multi_at") {
        JsonVal body;
        if (json_parse(req.body, body)) {
            std::string text = body["text"].asString();
            std::string group = body["group_code"].asString();
            if (group.empty()) group = body["group"].asString();
            if (group.empty()) group = config_.default_target();
            std::vector<std::pair<std::string, std::string>> at_users;
            if (body["user_ids"].arr.size() > 0) {
                for (auto& uid : body["user_ids"].arr)
                    at_users.push_back({ uid.asString(), "" });
            } else if (body["users"].arr.size() > 0) {
                for (auto& u : body["users"].arr) {
                    std::string uid = u["user_id"].asString();
                    std::string nick = u["nickname"].asString();
                    if (!uid.empty()) at_users.push_back({ uid, nick });
                }
            }
            bool ok = send_group_multi_at(group, text, at_users);
            return HttpResponse().json("{\"ok\":" + std::string(ok ? "true" : "false")
                                       + ",\"at_count\":" + std::to_string(at_users.size()) + "}");
        }
        return HttpResponse().json("{\"error\":\"invalid params\"}");
    }

    // ── 缺失端点补充 ──
    if (path == "/api/diag/at-all") {
        // 前端 sendAtAll() 读取 diag.connected / diag.group_code
        std::ostringstream o;
        o << "{\"ok\":true,\"connected\":" << (bot_connected_.load() ? "true" : "false")
          << ",\"group_code\":\"" << config_.default_target() << "\"}";
        return HttpResponse().json(o.str());
    }
    // ── QQ Bot 通道 ──
    if (path == "/api/qqbot/status") {
        return HttpResponse().json(qqbot_status_json());
    }
    if (path == "/api/qqbot/connect") {
        JsonVal body;
        json_parse(req.body, body);
        qqbot_configure(body["app_id"].asString(), body["app_secret"].asString(), true);
        bool ok = qqbot_start();
        std::string j = "{\"ok\":" + std::string(ok ? "true" : "false")
                      + ",\"status\":" + json_quote(qqbot_channel().status_text()) + "}";
        return HttpResponse().json(j);
    }
    if (path == "/api/qqbot/disconnect") {
        qqbot_stop();
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/qqbot/send") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        std::string target = body["target"].asString();
        std::string text = body["text"].asString();
        bool is_group = body["is_group"].asBool();
        if (target.empty() || text.empty())
            return HttpResponse().json("{\"ok\":false,\"error\":\"target/text required\"}");
        bool ok = qqbot_send(target, text, is_group);
        return HttpResponse().json(std::string("{\"ok\":") + (ok ? "true" : "false") + "}");
    }

    // ── 微信 ClawBot 通道 ──
    if (path == "/api/weixin/status") {
        sync_weixin_credentials();
        return HttpResponse().json(weixin_status_json());
    }
    if (path == "/api/weixin/login") {
        bool ok = weixin_login_begin();
        std::string j = "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"state\":"
                      + json_quote(weixin_channel().login_state()) + ",\"qrcode_img\":"
                      + json_quote(weixin_channel().qrcode_content()) + "}";
        return HttpResponse().json(j);
    }
    if (path == "/api/weixin/logout") {
        weixin_logout();
        return HttpResponse().json("{\"ok\":true}");
    }
    if (path == "/api/weixin/send") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        std::string to = body["to_user_id"].asString();
        std::string text = body["text"].asString();
        if (to.empty() || text.empty())
            return HttpResponse().json("{\"ok\":false,\"error\":\"to_user_id/text required\"}");
        bool ok = weixin_send(to, text);
        return HttpResponse().json(std::string("{\"ok\":") + (ok ? "true" : "false") + "}");
    }

    // ── 微信：媒体 / typing / 实名 / PIN ──
    if (path == "/api/weixin/send-media") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        int mt = body["media_type"].asInt();
        if (mt != 1 && mt != 2 && mt != 3) mt = 3;
        std::string err;
        bool ok = weixin_send_media(body["to_user_id"].asString(),
                                    body["file_path"].asString(), mt, err);
        std::string j = "{\"ok\":" + std::string(ok ? "true" : "false");
        if (!ok) j += ",\"error\":" + json_quote(err);
        j += "}";
        return HttpResponse().json(j);
    }
    if (path == "/api/weixin/download") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        std::string err;
        bool ok = weixin_download_media(body["full_url"].asString(),
                                        body["encrypt_query_param"].asString(),
                                        body["aes_key"].asString(),
                                        body["save_path"].asString(), err);
        std::string j = "{\"ok\":" + std::string(ok ? "true" : "false");
        if (!ok) j += ",\"error\":" + json_quote(err);
        j += "}";
        return HttpResponse().json(j);
    }
    if (path == "/api/weixin/typing") {
        JsonVal body;
        json_parse(req.body, body);
        bool ok = weixin_typing(body["to_user_id"].asString(), body["on"].asBool());
        return HttpResponse().json(std::string("{\"ok\":") + (ok ? "true" : "false") + "}");
    }
    if (path == "/api/weixin/realname-auth") {
        std::string auth_url, ticket, err;
        bool ok = weixin_realname_auth(auth_url, ticket, err);
        std::string j = "{\"ok\":" + std::string(ok ? "true" : "false");
        if (ok) j += ",\"auth_url\":" + json_quote(auth_url) + ",\"ticket\":" + json_quote(ticket);
        else j += ",\"error\":" + json_quote(err);
        j += "}";
        return HttpResponse().json(j);
    }
    if (path == "/api/weixin/realname-query") {
        JsonVal body;
        json_parse(req.body, body);
        int st = weixin_realname_query(body["ticket"].asString());
        return HttpResponse().json("{\"ok\":true,\"auth_status\":" + std::to_string(st) + "}");
    }
    if (path == "/api/weixin/verify-code") {
        JsonVal body;
        json_parse(req.body, body);
        weixin_submit_pin(body["code"].asString());
        return HttpResponse().json("{\"ok\":true}");
    }

    if (path == "/api/qqbot/send-media") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        std::string target = body["target"].asString();
        std::string url = body["url"].asString();
        std::string fpath = body["file_path"].asString();
        int ft = body["file_type"].asInt();
        if (ft < 1 || ft > 4) ft = 1;
        bool is_group = body["is_group"].asBool();
        std::string err;
        bool ok = qqbot_send_media(target, url, fpath, ft, is_group, err);
        std::string j = "{\"ok\":" + std::string(ok ? "true" : "false");
        if (!ok) j += ",\"error\":" + json_quote(err);
        j += "}";
        return HttpResponse().json(j);
    }

    if (path == "/api/weixin/media") {
        return HttpResponse().json(weixin_media_json());
    }
    if (path == "/api/qqbot/send-raw") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        std::string target = body["target"].asString();
        bool is_group = body["is_group"].asBool();
        std::string payload;
        if (!body["payload"].obj.empty()) payload = json_compact(body["payload"]);
        else payload = body["payload_json"].asString();
        std::string err;
        bool ok = qqbot_send_raw(target, is_group, payload, err);
        std::string j = "{\"ok\":" + std::string(ok ? "true" : "false");
        if (!ok) j += ",\"error\":" + json_quote(err);
        j += "}";
        return HttpResponse().json(j);
    }

    // ── 多平台消息（主界面通道切换用）──
    if (path == "/api/channels/conversations") {
        std::string ch;
        auto itc = req.query_params.find("channel");
        if (itc != req.query_params.end()) ch = itc->second;
        return HttpResponse().json(channel_conversations_json(ch));
    }
    if (path == "/api/channels/messages") {
        std::string ch, peer;
        int limit = 100;
        auto itc = req.query_params.find("channel");
        if (itc != req.query_params.end()) ch = itc->second;
        auto itp = req.query_params.find("peer");
        if (itp != req.query_params.end()) peer = itp->second;
        auto itl = req.query_params.find("limit");
        if (itl != req.query_params.end()) limit = std::atoi(itl->second.c_str());
        return HttpResponse().json(channel_messages_json(ch, peer, limit));
    }

    // ── 思考气泡：前端手动控制（三平台统一入口）──
    //   yuanbao: RUNNING/FINISH 心跳（真正点亮元宝"思考中"）
    //   weixin : sendTyping 输入状态
    //   qqbot  : 官方 Bot API 无对应能力 → 明确返回不支持
    if (path == "/api/bubble") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        std::string ch = body["channel"].asString();
        bool on = (body["action"].asString() == "start");
        std::string target = body["target"].asString();
        if (ch == "qqbot")
            return HttpResponse().json("{\"ok\":false,\"error\":\"QQ 开放平台没有思考气泡接口\"}");
        if (ch == "weixin") {
            bool ok = weixin_typing(target, on);
            std::string j = "{\"ok\":" + std::string(ok ? "true" : "false");
            if (!ok) j += ",\"error\":\"需先收到该用户消息（拿 typing_ticket）\"";
            j += "}";
            return HttpResponse().json(j);
        }
        bool is_group = body["is_group"].asBool();
        std::string group = body["group"].asString();
        if (target.empty())
            return HttpResponse().json("{\"ok\":false,\"error\":\"target 为空\"}");
        if (on) heartbeat_start_chat(!is_group, group, target);
        else heartbeat_finish_chat(!is_group, group, target);
        return HttpResponse().json("{\"ok\":true}");
    }

    // ── 删除某条消息（内存缓存 + 日志文件同时剔除）──
    if (path == "/api/messages/delete") {
        JsonVal body;
        if (!json_parse(req.body, body))
            return HttpResponse().json("{\"ok\":false,\"error\":\"bad json\"}");
        std::string mid = body["msg_id"].asString();
        if (mid.empty())
            return HttpResponse().json("{\"ok\":false,\"error\":\"msg_id required\"}");
        int removed = 0;
        {
            std::lock_guard<std::mutex> l(msg_mu_);
            for (auto it = msg_cache_.begin(); it != msg_cache_.end();) {
                if ((*it)["msg_id"].asString() == mid) { it = msg_cache_.erase(it); ++removed; }
                else ++it;
            }
        }
        DIR* d = opendir("./logs");
        if (d) {
            struct dirent* ent;
            while ((ent = readdir(d))) {
                std::string n = ent->d_name;
                if (n.rfind("messages_", 0) != 0 || n.find(".log") == std::string::npos) continue;
                const std::string fp = "./logs/" + n;
                std::ifstream in(fp.c_str());
                if (!in.is_open()) continue;
                std::vector<std::string> keep;
                std::string line;
                bool changed = false;
                const std::string pat1 = "\"msg_id\":\"" + mid + "\"";
                const std::string pat2 = "\"msg_id\": \"" + mid + "\"";
                while (std::getline(in, line)) {
                    if (line.find(pat1) != std::string::npos || line.find(pat2) != std::string::npos) {
                        changed = true;
                        ++removed;
                        continue;
                    }
                    keep.push_back(line);
                }
                in.close();
                if (changed) {
                    std::ofstream out(fp.c_str(), std::ios::trunc);
                    for (auto& k : keep) out << k << "\n";
                }
            }
            closedir(d);
        }
        {
            std::lock_guard<std::mutex> lk(msg_cache_map_mu_);
            msg_cache_map_.clear();
        }
        return HttpResponse().json("{\"ok\":true,\"removed\":" + std::to_string(removed) + "}");
    }

    if (path.find("/api/group/name") == 0) {
        std::ostringstream o;
        o << "{\"ok\":true,\"group_name\":\"" << config_.default_target() << "\"}";
        return HttpResponse().json(o.str());
    }

    return HttpResponse().not_found();
}

// =====================================================================
//  Flood 实现
// =====================================================================
std::string YuanbaoServer::flood_start(const std::string& text, int count, int delay,
                                        int batch, const std::string& mode,
                                        const std::string& group) {
    (void)batch;
    flood::FloodMode fm = flood::FloodMode::RANDOM;
    std::string m2 = mode;
    std::transform(m2.begin(), m2.end(), m2.begin(), ::tolower);
    if (m2 == "fullwidth") fm = flood::FloodMode::FULLWIDTH;
    else if (m2 == "mock" || m2 == "random") fm = flood::FloodMode::MOCK;
    else if (m2 == "zalgo") fm = flood::FloodMode::ZALGO;
    else if (m2 == "repeat") fm = flood::FloodMode::REPEAT;
    else if (m2 == "alternate") fm = flood::FloodMode::ALTERNATE;
    else if (m2 == "emoji") fm = flood::FloodMode::EMOJI;
    else if (m2 == "ghost") fm = flood::FloodMode::GHOST;
    else if (m2 == "matrix") fm = flood::FloodMode::MATRIX;
    else if (m2 == "earthquake") fm = flood::FloodMode::EARTHQUAKE;
    else if (m2 == "bubble") fm = flood::FloodMode::BUBBLE;
    else if (m2 == "firework") fm = flood::FloodMode::FIREWORK;
    else if (m2 == "rainbow") fm = flood::FloodMode::RAINBOW;
    else if (m2 == "storm") fm = flood::FloodMode::STORM;
    else if (m2 == "tsunami") fm = flood::FloodMode::TSUNAMI;
    else if (m2 == "quantum") fm = flood::FloodMode::QUANTUM;

    flood::FloodTask task;
    task.text = text; task.count = count; task.delay_ms = delay;
    task.batch_size = batch; task.mode = fm; task.group_code = group;
    return flood_engine_.create_task(task);
}

void YuanbaoServer::flood_cancel(const std::string& id) { flood_engine_.cancel_task(id); }

std::string YuanbaoServer::flood_stats() {
    auto fs = flood_engine_.get_stats();
    std::ostringstream oss;
    oss << "{\"total_tasks\":" << fs.total_tasks
        << ",\"total_sent\":" << fs.total_sent
        << ",\"active_tasks\":" << fs.active_tasks << "}";
    return oss.str();
}

// =====================================================================
//  构造 / 析构
// =====================================================================
YuanbaoServer::YuanbaoServer() {}
YuanbaoServer::~YuanbaoServer() { stop(); }

bool YuanbaoServer::load_config(const std::string& path) {
    if (!config_.load(path)) {
        std::cerr << "[Config] 加载失败: " << path << "\n";
        return false;
    }
    std::cout << "[Config] OK\n";
    std::cout << "  AppKey: " << config_.app_key.substr(0, 8) << "...\n";
    std::cout << "  API: " << config_.api_domain << "\n";
    std::cout << "  WS: " << config_.ws_url << "\n";
    std::cout << "  默认目标群: " << config_.default_target() << "\n";

    return true;
}

bool YuanbaoServer::start_no_http() {
    if (running_.load()) return true;
    running_ = true;

    // 绑定刷屏引擎的发送回调（此前未设置，导致刷屏任务不发任何消息）
    flood_set_sender([this](const std::string& group, const std::string& text) {
        send_group_text(group, text);
    });


    // 扫描 ico 目录，建立贴纸名称 → 本地图标映射（前端贴纸图标改用本地 ico）
    stickers_.scan_icons("ico");

    std::cout << "============================================================\n";
    std::cout << "  Yuanbao Bot Pure GUI (no HTTP server)\n";
    std::cout << "============================================================\n";
    std::cout << "  Frontend: 原生 QML（qrc:/qml，无网络端口）\n";
    std::cout << "  Bot API: 进程内桥（route_api 直调）\n";
    register_channel_callbacks();   // QQ/微信入站消息 → 通道消息表
    // ── 多平台通道：按已保存的凭证自动恢复 ──
    if (config_.qqbot.enabled && !config_.qqbot.app_id.empty()
        && !config_.qqbot.app_secret.empty()) {
        qqbot_.configure(config_.qqbot);
        // 注意：start() 内部会同步请求 AccessToken（最长 10s），
        // 放到后台线程，避免拖慢程序启动。
        spawn_bg([this]() { if (qqbot_.start()) std::cout << "[QQBot] 已按配置自动启动\n"; });
    }
    if (!config_.weixin.bot_token.empty()) {
        weixin_.restore(config_.weixin);
        std::cout << "[Weixin] 已恢复登录态并开始长轮询\n";
    }
    std::cout << "------------------------------------------------------------\n";

    // ← 修改：启动后自动连接当前 Bot（后台线程，不阻塞 UI）。
    //   无论用户是否手动切换/点击连接，程序一启动就自动连接并监听消息。
    if (!config_.app_key.empty() || !config_.bots.empty()) {
        if (!bot_connecting_.load()) {
            bot_connecting_ = true;
            spawn_bg([this]() { bot_connect(); bot_connecting_ = false; });
        }
    }
    return true;
}

// =====================================================================
//  回复状态心跳（思考气泡）：RUNNING=1 / FINISH=2
// =====================================================================
Bytes YuanbaoServer::bot_ws_build_group_heartbeat(const std::string& group, const std::string& to,
                                                  int heartbeat, uint64_t send_time_ms) {
    Bytes data = proto::encode_send_group_heartbeat(config_.yuanbao_id, to, group,
                                                    (int64_t)send_time_ms, heartbeat);
    Bytes head = proto::encode_conn_head(0, "send_group_heartbeat", ++bot_seq_no_,
                                         util::random_hex_id(), "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, data));
}

Bytes YuanbaoServer::bot_ws_build_private_heartbeat(const std::string& to, int heartbeat) {
    Bytes data = proto::encode_send_private_heartbeat(config_.yuanbao_id, to, heartbeat);
    Bytes head = proto::encode_conn_head(0, "send_private_heartbeat", ++bot_seq_no_,
                                         util::random_hex_id(), "yuanbao_openclaw_proxy");
    return proto::build_ws_frame(2, proto::encode_conn_msg(head, data));
}

bool YuanbaoServer::heartbeat_send(bool is_group, const std::string& group, const std::string& to,
                                   int heartbeat, uint64_t send_time_ms) {
    if (config_.yuanbao_id.empty() || to.empty() || bot_ws_fd_ < 0) return false;
    Bytes frame = is_group ? bot_ws_build_group_heartbeat(group, to, heartbeat, send_time_ms)
                           : bot_ws_build_private_heartbeat(to, heartbeat);
    return bot_ws_send_bytes(frame);
}

// 活跃会话落盘：进程被强杀后，下次启动据此补发 FINISH，避免"思考中"永久残留
std::string YuanbaoServer::hb_sessions_path() const {
    return "logs/hb_sessions.txt";
}

void YuanbaoServer::hb_persist_locked() {
    std::ofstream f(hb_sessions_path().c_str(), std::ios::trunc);
    if (!f.is_open()) return;
    for (auto& kv : hb_sessions_) {
        f << (kv.second->is_group ? "g" : "c") << "\t" << kv.second->group << "\t"
          << kv.second->to << "\n";
    }
}

// 是否被本 bot @：只认 @ 元素（TIMCustomElem + elem_type=1002）的 user_id == 本 bot id

void YuanbaoServer::heartbeat_start(bool is_group, const std::string& group, const std::string& to) {
    if (to.empty() || (is_group && group.empty())) return;
    std::string key = is_group ? ("g:" + group + ":" + to) : ("c:" + to);
    {
        std::lock_guard<std::mutex> l(hb_mu_);
        auto it = hb_sessions_.find(key);
        if (it != hb_sessions_.end()) {
            it->second->stop = false;
            it->second->need_finish = false;   // 重新点亮 → 取消待补发，避免旧 FINISH 误收新气泡
            it->second->start_ms = util::now_ms();
            it->second->last_emit_ms = (int64_t)util::now_ms();
        } else {
            auto s = std::make_shared<HBSession>();
            s->is_group = is_group;
            s->group = group;
            s->to = to;
            s->start_ms = util::now_ms();
            s->last_emit_ms = (int64_t)s->start_ms;
            hb_sessions_[key] = s;
        }
        hb_persist_locked();
    }
    // 立即发一次 RUNNING，气泡马上亮（不等 2s 轮询）
    heartbeat_send(is_group, group, to, 1, util::now_ms());
    // 排查用轻量日志（GUI 模式下 stdout 不可见）
    {
        std::ofstream lf("logs/hb_debug.log", std::ios::app);
        if (lf.is_open())
            lf << "[" << util::now_ms() << "] RUNNING "
               << (is_group ? ("group=" + group) : std::string("c2c")) << " peer=" << to << "\n";
    }
    if (!hb_thread_started_.exchange(true)) {
        if (hb_thread_.joinable()) hb_thread_.join();
        hb_thread_ = std::thread([this]() { heartbeat_loop(); });
    }
}

void YuanbaoServer::heartbeat_start_chat(bool is_c2c, const std::string& group, const std::string& peer) {
    if (peer.empty()) return;
    if (is_c2c) heartbeat_start(false, "", peer);
    else if (!group.empty()) heartbeat_start(true, group, peer);
}

void YuanbaoServer::heartbeat_finish(bool is_group, const std::string& group, const std::string& to) {
    if (to.empty()) return;
    std::string key = is_group ? ("g:" + group + ":" + to) : ("c:" + to);
    bool sent = heartbeat_send(is_group, group, to, 2, util::now_ms());   // FINISH
    {
        std::ofstream lf("logs/hb_debug.log", std::ios::app);
        if (lf.is_open())
            lf << "[" << util::now_ms() << "] FINISH(" << (sent ? "sent" : "pending") << ") "
               << (is_group ? ("group=" + group) : std::string("c2c")) << " peer=" << to << "\n";
    }
    std::lock_guard<std::mutex> l(hb_mu_);
    auto it = hb_sessions_.find(key);
    if (it == hb_sessions_.end()) { hb_persist_locked(); return; }
    it->second->stop = true;                 // 停止续发 RUNNING
    if (sent) {
        hb_sessions_.erase(it);              // 已收尾：从活跃表移除
    } else {
        // 连接不可用：保留记录，连接恢复后补发；进程重启时由启动清理补发
        it->second->need_finish = true;
        if (it->second->need_finish_since == 0) it->second->need_finish_since = util::now_ms();
    }
    hb_persist_locked();
}

void YuanbaoServer::heartbeat_finish_chat(bool is_c2c, const std::string& group, const std::string& peer) {
    if (peer.empty()) return;
    if (is_c2c) heartbeat_finish(false, "", peer);
    else if (!group.empty()) heartbeat_finish(true, group, peer);
}

void YuanbaoServer::heartbeat_finish_all() {
    std::vector<std::shared_ptr<HBSession>> all;
    {
        std::lock_guard<std::mutex> l(hb_mu_);
        for (auto& kv : hb_sessions_) all.push_back(kv.second);
    }
    for (auto& s : all) heartbeat_finish(s->is_group, s->group, s->to);
    if (!all.empty()) std::cout << "[气泡] 退出前收尾 " << all.size() << " 个思考中状态\n";
}

void YuanbaoServer::heartbeat_loop() {
    while (true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (!hb_thread_started_.load()) break;
        std::vector<std::shared_ptr<HBSession>> active, pending;
        {
            std::lock_guard<std::mutex> l(hb_mu_);
            for (auto& kv : hb_sessions_) {
                if (kv.second->need_finish) pending.push_back(kv.second);
                else if (!kv.second->stop) active.push_back(kv.second);
            }
        }
        uint64_t now = util::now_ms();

        // 1) 断线后补发未送达的 FINISH
        for (auto& s : pending) {
            if (bot_ws_fd_ < 0) break;                     // 仍离线：等下一轮
            if (now - s->need_finish_since > 600000) {     // 10 分钟仍无法送达 → 放弃
                std::lock_guard<std::mutex> l(hb_mu_);
                hb_sessions_.erase(s->is_group ? ("g:" + s->group + ":" + s->to) : ("c:" + s->to));
                hb_persist_locked();
                continue;
            }
            if (heartbeat_send(s->is_group, s->group, s->to, 2, now)) {
                std::lock_guard<std::mutex> l(hb_mu_);
                hb_sessions_.erase(s->is_group ? ("g:" + s->group + ":" + s->to) : ("c:" + s->to));
                hb_persist_locked();
                std::cout << "[气泡] 连接已恢复，补发 FINISH → "
                          << (s->is_group ? s->group : ("私聊 " + s->to)) << "\n";
            }
        }

        // 2) 活跃会话：每 2s 续发 RUNNING（是否收起由前端手动 FINISH 决定）
        for (auto& s : active) {
            int64_t elapsed = (int64_t)(now - s->last_emit_ms);
            if (elapsed >= 2000) {
                heartbeat_send(s->is_group, s->group, s->to, 1, now);
                std::lock_guard<std::mutex> l(hb_mu_);
                s->last_emit_ms = (int64_t)now;
            }
        }
    }
}

// 连接就绪后清理上次进程残留的气泡（读 logs/hb_sessions.txt，逐条补发 FINISH）
int YuanbaoServer::heartbeat_cleanup_stale() {
    if (bot_ws_fd_ < 0) return 0;
    int n = 0;
    std::ifstream f(hb_sessions_path().c_str());
    if (!f.is_open()) return 0;
    std::vector<std::pair<bool, std::pair<std::string, std::string>>> items;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        bool is_group = (line.substr(0, t1) == "g");
        std::string g = line.substr(t1 + 1, t2 - t1 - 1);
        std::string to = line.substr(t2 + 1);
        if (!to.empty()) items.push_back(std::make_pair(is_group, std::make_pair(g, to)));
    }
    f.close();
    for (auto& it : items) {
        if (heartbeat_send(it.first, it.second.first, it.second.second, 2, util::now_ms())) n++;
    }
    std::remove(hb_sessions_path().c_str());
    if (n > 0) std::cout << "[气泡] 已清理上次残留的思考中状态 " << n << " 条\n";
    return n;
}

// 登记一个后台任务线程（替代 detach）。已结束的线程在此顺手回收。
void YuanbaoServer::spawn_bg(std::function<void()> fn) {
    std::lock_guard<std::mutex> l(bg_mu_);
    for (auto it = bg_tasks_.begin(); it != bg_tasks_.end();) {
        if (it->done->load()) {
            if (it->th.joinable()) it->th.join();
            it = bg_tasks_.erase(it);
        } else {
            ++it;
        }
    }
    auto done = std::make_shared<std::atomic<bool>>(false);
    bg_tasks_.push_back(BgTask{
        std::thread([fn, done]() {
            fn();
            done->store(true);
        }),
        done});
}

void YuanbaoServer::stop() {
    if (!running_.load()) return;
    heartbeat_finish_all();      // 退出前收起所有"思考中"气泡
    running_ = false;
    bot_running_ = false;
    flood_engine_.shutdown();    // 取消刷屏任务并等其线程退出（否则析构后仍被访问）
    msg_logger_.stop();
    if (bot_ws_thread_.joinable()) bot_ws_thread_.join();
    hb_thread_started_ = false;
    if (hb_thread_.joinable()) hb_thread_.join();
    // 后台任务（异步连接 / 批量发送 / 通道自启）统一 join，杜绝 use-after-free
    {
        std::lock_guard<std::mutex> l(bg_mu_);
        for (auto& t : bg_tasks_)
            if (t.th.joinable()) t.th.join();
        bg_tasks_.clear();
    }
    if (bot_ws_fd_ >= 0) { close_socket(bot_ws_fd_); bot_ws_fd_ = -1; }
    std::cout << "[Server] Stopped\n";
}


// =====================================================================
//  QQ Bot 通道实现
// =====================================================================
QQBotChannel::~QQBotChannel() { stop(); }

void QQBotChannel::configure(const QQBotConfig& c) {
    std::lock_guard<std::mutex> l(mu_);
    cfg_ = c;
}

std::string QQBotChannel::status_text() const {
    std::lock_guard<std::mutex> l(mu_);
    return status_;
}

std::string QQBotChannel::status_json() const {
    std::lock_guard<std::mutex> l(mu_);
    JsonVal v;
    v["channel"] = "qqbot";
    v["enabled"] = cfg_.enabled;
    v["connected"] = connected_.load();
    v["running"] = running_.load();
    v["status"] = status_;
    v["app_id"] = cfg_.app_id;
    v["token_cached"] = !token_.empty();
    v["msg_count"] = (double)msg_count_.load();
    return json_compact(v);
}

bool QQBotChannel::refresh_token_locked(bool force) {
    long long now_ms = (long long)util::now_ms();
    if (!force && !token_.empty() && now_ms < token_expire_at_ - 60000) return true;
    if (cfg_.app_id.empty() || cfg_.app_secret.empty()) {
        status_ = "缺少 AppID/AppSecret";
        return false;
    }

    JsonVal body;
    body["appId"] = cfg_.app_id;
    body["clientSecret"] = cfg_.app_secret;

    std::string resp;
    int code = https_post("bots.qq.com", 443, "/app/getAppAccessToken",
                          json_compact(body), {}, resp, 15000);
    if (code / 100 != 2) {
        status_ = "获取 AccessToken 失败 (HTTP " + std::to_string(code) + ")";
        std::cerr << "[QQBot] " << status_ << " " << resp.substr(0, 180) << "\n";
        return false;
    }
    JsonVal r;
    if (!json_parse(resp, r)) {
        status_ = "AccessToken 响应解析失败";
        return false;
    }
    std::string at = r["access_token"].asString();
    if (at.empty()) {
        status_ = "AccessToken 为空";
        std::cerr << "[QQBot] " << status_ << ": " << resp.substr(0, 160) << "\n";
        return false;
    }
    long long exp = (long long)r["expires_in"].asDouble();
    if (exp <= 0) exp = 7200;
    token_ = at;
    token_expire_at_ = now_ms + exp * 1000;
    std::cout << "[QQBot] AccessToken 已获取，有效期 " << exp << "s\n";
    return true;
}

std::string QQBotChannel::token_snapshot() {
    std::lock_guard<std::mutex> l(mu_);
    if (!refresh_token_locked(false)) return std::string();
    return token_;
}

void QQBotChannel::ws_close() {
#ifndef YUANBAO_NO_OPENSSL
    if (ssl_) { SSL_shutdown(ssl_); SSL_free(ssl_); ssl_ = nullptr; }
    if (ssl_ctx_) { SSL_CTX_free(ssl_ctx_); ssl_ctx_ = nullptr; }
#endif
    if (fd_ >= 0) { close_socket(fd_); fd_ = -1; }
}

bool QQBotChannel::ws_open() {
    ws_close();
    const std::string host = "api.sgroup.qq.com";
    const std::string path = "/websocket";

    fd_ = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0) return false;
    yb_platform::set_recv_timeout(fd_, 1000);
    yb_platform::set_send_timeout(fd_, 15000);

    struct hostent* he = gethostbyname(host.c_str());
    if (!he) { ws_close(); return false; }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(443);
    memcpy(&addr.sin_addr, he->h_addr, (size_t)he->h_length);
    if (connect(fd_, (struct sockaddr*)&addr, sizeof(addr)) < 0) { ws_close(); return false; }

#ifndef YUANBAO_NO_OPENSSL
    ssl_ctx_ = SSL_CTX_new(TLS_client_method());
    if (!ssl_ctx_) { ws_close(); return false; }
    SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_2_VERSION);
    SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_NONE, nullptr);
    ssl_ = SSL_new(ssl_ctx_);
    if (!ssl_) { ws_close(); return false; }
    SSL_set_fd(ssl_, fd_);
    SSL_set_tlsext_host_name(ssl_, host.c_str());
    if (SSL_connect(ssl_) != 1) { ws_close(); return false; }
#endif

    std::string rnd = util::random_id(16);
    std::string key = proto::base64_encode((uint8_t*)rnd.data(), rnd.size());
    std::string req =
        "GET " + path + " HTTP/1.1\r\n"
        "Host: " + host + "\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: " + key + "\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "User-Agent: YuanbaoGUI-QQBot/1.0\r\n\r\n";

    std::string resp;
    char buf[1024];
#ifndef YUANBAO_NO_OPENSSL
    if (SSL_write(ssl_, req.data(), (int)req.size()) <= 0) { ws_close(); return false; }
    while (resp.find("\r\n\r\n") == std::string::npos && resp.size() < 8192) {
        int n = SSL_read(ssl_, buf, sizeof(buf));
        if (n <= 0) break;
        resp.append(buf, (size_t)n);
    }
#else
    if (send(fd_, req.data(), (int)req.size(), 0) <= 0) { ws_close(); return false; }
    while (resp.find("\r\n\r\n") == std::string::npos && resp.size() < 8192) {
        int n = recv(fd_, buf, sizeof(buf), 0);
        if (n <= 0) break;
        resp.append(buf, (size_t)n);
    }
#endif
    if (resp.find(" 101") == std::string::npos) {
        std::cerr << "[QQBot] WS 握手失败: " << resp.substr(0, 120) << "\n";
        ws_close();
        return false;
    }
    return true;
}

bool QQBotChannel::ws_send_text(const std::string& text) {
    if (fd_ < 0) return false;
    Bytes payload(text.begin(), text.end());
    Bytes frame = proto::build_ws_frame(1, payload, true);
    size_t off = 0;
    while (off < frame.size()) {
#ifndef YUANBAO_NO_OPENSSL
        if (!ssl_) return false;
        int n = SSL_write(ssl_, frame.data() + off, (int)(frame.size() - off));
#else
        int n = send(fd_, frame.data() + off, (int)(frame.size() - off), 0);
#endif
        if (n <= 0) return false;
        off += (size_t)n;
    }
    return true;
}

void QQBotChannel::handle_payload(const std::string& text) {
    JsonVal m;
    if (!json_parse(text, m)) return;
    int op = m["op"].asInt();
    if (m["s"].is_number()) last_seq_ = m["s"].asInt();

    if (op == 10) {                                  // Hello
        int hb = m["d"]["heartbeat_interval"].asInt();
        hb_interval_ms_ = hb > 0 ? hb : 41250;
        std::string token = token_snapshot();
        if (token.empty()) { status_ = "Identify 失败：无 AccessToken"; return; }

        JsonVal id;
        id["op"] = 2;
        JsonVal d;
        d["token"] = "QQBot " + token;
        d["intents"] = (double)cfg_.intents;
        JsonVal shard;          // JsonVal 无带参构造，用 operator[](size_t) 逐项赋值
        shard[(size_t)0] = 0.0;
        shard[(size_t)1] = 1.0;
        d["shard"] = shard;
        JsonVal props;
        props["$os"] = "Windows";
        props["$browser"] = "YuanbaoGUI";
        props["$device"] = "YuanbaoGUI";
        d["properties"] = props;
        id["d"] = d;
        ws_send_text(json_compact(id));
        {
            std::lock_guard<std::mutex> l(mu_);
            status_ = "已鉴权，等待 READY";
        }
        next_hb_ms_ = (long long)util::now_ms() + 1000;
        return;
    }
    if (op == 11) return;                            // 心跳 ACK
    if (op == 7) { connected_ = false; return; }     // 要求重连
    if (op == 9) { connected_ = false; return; }     // session 失效
    if (op != 0) return;

    std::string t = m["t"].asString();
    if (t == "READY") {
        connected_ = true;
        {
            std::lock_guard<std::mutex> l(mu_);
            status_ = "已连接（READY）";
        }
    // 记录入站消息 ID：QQ 的「被动回复」必须带 msg_id，否则受主动消息配额限制
    {
        std::string mid = m["d"]["id"].asString();
        std::string gid = m["d"]["group_openid"].asString();
        std::string uid = m["d"]["author"]["user_openid"].asString();
        if (uid.empty()) uid = m["d"]["author"]["id"].asString();
        std::string tgt = !gid.empty() ? gid : uid;
        if (!mid.empty() && !tgt.empty()) {
            std::lock_guard<std::mutex> l(mu_);
            last_msg_ids_[tgt] = mid;
            msg_seq_[tgt] = 0;
        }
    }
        std::cout << "[QQBot] READY，网关连接成功\n";
        return;
    }
    if (t.empty()) return;

    msg_count_++;
    if (on_message_) on_message_(t, m["d"]);

    std::string who = m["d"]["author"]["id"].asString();
    if (who.empty()) who = m["d"]["author"]["user_openid"].asString();
    std::string content = m["d"]["content"].asString();
    std::cout << "[QQBot] 事件 " << t << " from=" << who;
    if (!content.empty()) std::cout << " 内容=" << content.substr(0, 60);
    std::cout << "\n";
}

void QQBotChannel::run() {
    while (running_.load()) {
        if (fd_ < 0) {
            {
                std::lock_guard<std::mutex> l(mu_);
                status_ = "连接中…";
            }
            connected_ = false;
            if (!ws_open()) {
                for (int i = 0; i < 6 && running_.load(); ++i)
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
            next_hb_ms_ = 0;
        }

        std::vector<uint8_t> buf;
        int n = 0;
        uint8_t tmp[16384];
#ifndef YUANBAO_NO_OPENSSL
        if (ssl_) {
            n = SSL_read(ssl_, tmp, sizeof(tmp));
            if (n > 0) buf.assign(tmp, tmp + n);
        }
#else
        n = recv(fd_, (char*)tmp, sizeof(tmp), 0);
        if (n > 0) buf.assign(tmp, tmp + n);
#endif
        if (n > 0) {
            size_t pos = 0;
            while (pos < buf.size()) {
                proto::WSFrame f = proto::parse_ws_frame(buf.data(), buf.size(), pos);
                if (f.opcode == 1 && !f.payload.empty())
                    handle_payload(std::string(f.payload.begin(), f.payload.end()));
                else if (f.opcode == 8) { connected_ = false; ws_close(); break; }
            }
        } else {
            connected_ = false;
            ws_close();
            continue;
        }

        long long now = (long long)util::now_ms();
        if (next_hb_ms_ > 0 && now >= next_hb_ms_) {
            JsonVal hb;
            hb["op"] = 1;
            hb["d"] = last_seq_ > 0 ? (double)last_seq_ : 0.0;
            ws_send_text(json_compact(hb));
            next_hb_ms_ = now + (hb_interval_ms_ > 0 ? hb_interval_ms_ : 41250);
        }
    }
    ws_close();
    connected_ = false;
    std::lock_guard<std::mutex> l(mu_);
    status_ = "已停止";
}

bool QQBotChannel::start() {
    if (running_.exchange(true)) return true;
    {
        std::lock_guard<std::mutex> l(mu_);
        if (cfg_.app_id.empty() || cfg_.app_secret.empty()) {
            status_ = "未配置 AppID/AppSecret";
            running_ = false;
            return false;
        }
        status_ = "启动中…";
        if (!refresh_token_locked(true)) {
            running_ = false;
            return false;
        }
    }
    if (th_.joinable()) th_.join();
    th_ = std::thread([this]() { run(); });
    return true;
}

void QQBotChannel::stop() {
    if (!running_.exchange(false)) return;
    ws_close();
    if (th_.joinable()) th_.join();
    std::lock_guard<std::mutex> l(mu_);
    status_ = "已停止";
}

bool QQBotChannel::http_send(const std::string& target, const std::string& content,
                             bool is_group, std::string& err) {
    std::string token = token_snapshot();
    if (token.empty()) { err = "无可用 AccessToken"; return false; }
    if (target.empty()) { err = "target 为空"; return false; }

    JsonVal body;
    body["content"] = content;
    body["msg_type"] = 0;

    std::string path = is_group ? ("/v2/groups/" + target + "/messages")
                                : ("/v2/users/" + target + "/messages");
    std::map<std::string, std::string> hdrs;
    hdrs["Authorization"] = "QQBot " + token;
    hdrs["X-Union-Appid"] = cfg_.app_id;

    std::string resp;
    int code = https_post("api.sgroup.qq.com", 443, path, json_compact(body), hdrs, resp, 15000);
    if (code / 100 != 2) {
        err = "HTTP " + std::to_string(code) + ": " + resp.substr(0, 180);
        std::cerr << "[QQBot] 发送失败 " << err << "\n";
        return false;
    }
    return true;
}

// ── QQ Bot：透传高级消息（markdown + keyboard / ark / embed）──
bool QQBotChannel::send_raw(const std::string& target, bool is_group,
                            const std::string& payload_json, std::string& err) {
    if (target.empty() || payload_json.empty()) { err = "target/payload 为空"; return false; }
    std::string token = token_snapshot();
    if (token.empty()) { err = "无可用 AccessToken"; return false; }

    JsonVal body;
    if (!json_parse(payload_json, body)) { err = "payload 不是合法 JSON"; return false; }

    // 自动补被动回复参数（用户没显式给时）
    if (body["msg_id"].asString().empty()) {
        std::string msg_id;
        int seq = 0;
        {
            std::lock_guard<std::mutex> l(mu_);
            auto it = last_msg_ids_.find(target);
            if (it != last_msg_ids_.end()) msg_id = it->second;
            if (!msg_id.empty()) seq = ++msg_seq_[target];
        }
        if (!msg_id.empty()) {
            body["msg_id"] = msg_id;
            body["msg_seq"] = seq;
        }
    }

    std::map<std::string, std::string> hdrs;
    hdrs["Authorization"] = "QQBot " + token;
    hdrs["X-Union-Appid"] = cfg_.app_id;

    const std::string path = is_group ? ("/v2/groups/" + target + "/messages")
                                      : ("/v2/users/" + target + "/messages");
    std::string resp;
    int code = https_post("api.sgroup.qq.com", 443, path, json_compact(body), hdrs, resp, 20000);
    if (code / 100 != 2) {
        err = "HTTP " + std::to_string(code) + ": " + resp.substr(0, 200);
        std::cerr << "[QQBot] 高级消息发送失败 " << err << "\n";
        return false;
    }
    std::cout << "[QQBot] 已发送高级消息 → " << target << "\n";
    return true;
}

bool YuanbaoServer::qqbot_send_raw(const std::string& target, bool is_group,
                                   const std::string& payload_json, std::string& err) {
    return qqbot_.send_raw(target, is_group, payload_json, err);
}

// ── QQ Bot：富媒体发送（URL 方式）──
bool QQBotChannel::send_media(const std::string& target, const std::string& media_url,
                              const std::string& file_path, int file_type, bool is_group,
                              std::string& err) {
    if (target.empty()) { err = "target 为空"; return false; }
    if (media_url.empty() && file_path.empty()) { err = "需要 url 或 file_path"; return false; }

    std::string token = token_snapshot();
    if (token.empty()) { err = "无可用 AccessToken"; return false; }

    std::map<std::string, std::string> hdrs;
    hdrs["Authorization"] = "QQBot " + token;
    hdrs["X-Union-Appid"] = cfg_.app_id;

    // 1) 上传：url 与 file_data(Base64) 二选一；srv_send_msg=false 只取 file_info
    JsonVal up;
    up["file_type"] = file_type;
    up["srv_send_msg"] = false;
    if (!file_path.empty()) {
        std::ifstream f(file_path.c_str(), std::ios::binary);
        if (!f.is_open()) { err = "无法读取文件: " + file_path; return false; }
        std::string bin((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        f.close();
        if (bin.empty()) { err = "文件为空"; return false; }
        up["file_data"] = proto::base64_encode((const uint8_t*)bin.data(), bin.size());
    } else {
        up["url"] = media_url;
    }

    const std::string up_path = is_group ? ("/v2/groups/" + target + "/files")
                                         : ("/v2/users/" + target + "/files");
    std::string uresp;
    int ucode = https_post("api.sgroup.qq.com", 443, up_path, json_compact(up), hdrs, uresp, 60000);
    if (ucode / 100 != 2) {
        err = "媒体上传失败 HTTP " + std::to_string(ucode) + ": " + uresp.substr(0, 180);
        std::cerr << "[QQBot] " << err << "\n";
        return false;
    }
    JsonVal ur;
    std::string file_info;
    if (json_parse(uresp, ur)) file_info = ur["file_info"].asString();
    if (file_info.empty()) {
        err = "上传未返回 file_info: " + uresp.substr(0, 160);
        std::cerr << "[QQBot] " << err << "\n";
        return false;
    }

    // 2) 发送：msg_type=7；有入站消息时走被动回复（带 msg_id / msg_seq）
    JsonVal media;
    media["file_info"] = file_info;
    JsonVal body;
    body["content"] = "";
    body["msg_type"] = 7;
    body["media"] = media;
    {
        std::string msg_id;
        int seq = 0;
        {
            std::lock_guard<std::mutex> l(mu_);
            auto it = last_msg_ids_.find(target);
            if (it != last_msg_ids_.end()) msg_id = it->second;
            if (!msg_id.empty()) seq = ++msg_seq_[target];
        }
        if (!msg_id.empty()) {
            body["msg_id"] = msg_id;
            body["msg_seq"] = seq;
        }
    }

    const std::string path = is_group ? ("/v2/groups/" + target + "/messages")
                                      : ("/v2/users/" + target + "/messages");
    std::string resp;
    int code = https_post("api.sgroup.qq.com", 443, path, json_compact(body), hdrs, resp, 30000);
    if (code / 100 != 2) {
        err = "富媒体消息发送失败 HTTP " + std::to_string(code) + ": " + resp.substr(0, 180);
        std::cerr << "[QQBot] " << err << "\n";
        return false;
    }
    std::cout << "[QQBot] 已发送媒体(file_type=" << file_type << ") → " << target << "\n";
    return true;
}

// 被动回复（带 msg_id/msg_seq；QQ 对主动消息有配额限制，被动回复更可靠）
bool QQBotChannel::send_text_reply(const std::string& target, const std::string& text,
                                   const std::string& msg_id, int msg_seq, bool is_group) {
    if (target.empty() || text.empty()) return false;
    std::string token = token_snapshot();
    if (token.empty()) return false;

    JsonVal body;
    body["content"] = text;
    body["msg_type"] = 0;
    if (!msg_id.empty()) {
        body["msg_id"] = msg_id;
        body["msg_seq"] = msg_seq;
    }
    std::map<std::string, std::string> hdrs;
    hdrs["Authorization"] = "QQBot " + token;
    hdrs["X-Union-Appid"] = cfg_.app_id;

    const std::string path = is_group ? ("/v2/groups/" + target + "/messages")
                                      : ("/v2/users/" + target + "/messages");
    std::string resp;
    int code = https_post("api.sgroup.qq.com", 443, path, json_compact(body), hdrs, resp, 15000);
    if (code / 100 != 2) {
        std::cerr << "[QQBot] 被动回复失败 HTTP " << code << " " << resp.substr(0, 160) << "\n";
        return false;
    }
    return true;
}

bool YuanbaoServer::qqbot_send_media(const std::string& target, const std::string& media_url,
                                     const std::string& file_path, int file_type, bool is_group,
                                     std::string& err) {
    return qqbot_.send_media(target, media_url, file_path, file_type, is_group, err);
}


bool QQBotChannel::send_text(const std::string& target, const std::string& text, bool is_group) {
    if (text.empty()) return false;

    // 优先走「被动回复」（带 msg_id/msg_seq）：QQ 对主动消息有配额限制
    {
        std::string msg_id;
        int seq = 0;
        {
            std::lock_guard<std::mutex> l(mu_);
            auto it = last_msg_ids_.find(target);
            if (it != last_msg_ids_.end()) msg_id = it->second;
            if (!msg_id.empty()) seq = ++msg_seq_[target];
        }
        if (!msg_id.empty())
            return send_text_reply(target, text, msg_id, seq, is_group);
    }
    std::string err;
    if (!http_send(target, text, is_group, err)) return false;
    std::cout << "[QQBot] 已发送 → " << (is_group ? "群 " : "用户 ") << target << "\n";
    return true;
}

// ── YuanbaoServer 侧封装 ──
void YuanbaoServer::qqbot_configure(const std::string& app_id, const std::string& app_secret,
                                    bool enable) {
    QQBotConfig c;
    c.app_id = app_id.empty() ? config_.qqbot.app_id : app_id;
    c.app_secret = app_secret.empty() ? config_.qqbot.app_secret : app_secret;
    c.enabled = enable;
    c.intents = config_.qqbot.intents;
    const bool changed = (c.app_id != config_.qqbot.app_id
                          || c.app_secret != config_.qqbot.app_secret
                          || c.enabled != config_.qqbot.enabled);
    config_.qqbot = c;
    qqbot_.configure(c);
    // 关键：前端填的 AppID/AppSecret 必须落盘，否则重启即丢
    if (changed) save_config();
}

bool YuanbaoServer::qqbot_start() {
    qqbot_.configure(config_.qqbot);
    return qqbot_.start();
}

void YuanbaoServer::qqbot_stop() { qqbot_.stop(); }

bool YuanbaoServer::qqbot_send(const std::string& target, const std::string& text, bool is_group) {
    return qqbot_.send_text(target, text, is_group);
}

std::string YuanbaoServer::qqbot_status_json() const { return qqbot_.status_json(); }

// =====================================================================
//  微信 ClawBot 通道实现
// =====================================================================
namespace {

std::string wx_url_encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.' || c == '~') {
            o.push_back((char)c);
        } else {
            o.push_back('%');
            o.push_back(hex[c >> 4]);
            o.push_back(hex[c & 15]);
        }
    }
    return o;
}

std::string wx_b64(const std::string& s) {
    return proto::base64_encode((const uint8_t*)s.data(), s.size());
}

} // namespace

WeixinBotChannel::~WeixinBotChannel() { stop(); }

std::string WeixinBotChannel::host_of() const {
    std::string b = cfg_.baseurl;
    size_t p = b.find("://");
    if (p != std::string::npos) b = b.substr(p + 3);
    size_t slash = b.find('/');
    if (slash != std::string::npos) b = b.substr(0, slash);
    return b.empty() ? std::string("ilinkai.weixin.qq.com") : b;
}

std::string WeixinBotChannel::path_of(const std::string& tail) const {
    return tail + (tail.find('?') == std::string::npos ? "?_cradle_hostname=g" : "&_cradle_hostname=g");
}

std::string WeixinBotChannel::qrcode_content() const {
    std::lock_guard<std::mutex> l(mu_);
    return qrcode_img_.empty() ? qrcode_ : qrcode_img_;
}

std::string WeixinBotChannel::login_state() const {
    std::lock_guard<std::mutex> l(mu_);
    return login_state_;
}

std::string WeixinBotChannel::context_for(const std::string& user_id) const {
    std::lock_guard<std::mutex> l(mu_);
    auto it = ctx_tokens_.find(user_id);
    return it == ctx_tokens_.end() ? std::string() : it->second;
}

// 统一的 JSON 请求：url_tail 形如 "/ilink/bot/getupdates"
bool WeixinBotChannel::http_json(const std::string& method, const std::string& url_tail,
                                 const std::string& body, bool with_auth,
                                 std::string& resp, int timeout_ms) {
    const std::string host = host_of();
    std::map<std::string, std::string> hdrs;
    hdrs["iLink-App-Id"] = "bot";
    hdrs["iLink-App-ClientVersion"] = "132104";        // 2.4.8 -> 0x00020408
    // X-WECHAT-UIN：随机 uint32 十进制字符串的 base64
    {
        static std::atomic<unsigned> seed{0};
        unsigned v = (unsigned)(util::now_ms() + (++seed) * 2654435761u);
        hdrs["X-WECHAT-UIN"] = wx_b64(std::to_string(v));
    }
    if (with_auth) {
        std::lock_guard<std::mutex> l(mu_);
        if (cfg_.bot_token.empty()) return false;
        hdrs["AuthorizationType"] = "ilink_bot_token";
        hdrs["Authorization"] = "Bearer " + cfg_.bot_token;
    }

    int code = https_request(method, host, 443, path_of(url_tail), body,
                             "application/json", hdrs, resp, timeout_ms);
    return code >= 200 && code < 300;
}

bool WeixinBotChannel::login_begin() {
    {
        std::lock_guard<std::mutex> l(mu_);
        login_state_ = "wait";
        qrcode_.clear();
        qrcode_img_.clear();
    }
    // JsonVal 无法表达"空数组"（空值会序列化成 null），这里直接手写固定 JSON，
    // 与协议文档给出的请求体完全一致。
    // JsonVal 无法表达「空数组」（空值会序列化成 null），这里按协议手写固定请求体。
    const std::string body =
        "{\"local_token_list\":[],"
        "\"base_info\":{\"channel_version\":\"2.4.8\",\"bot_agent\":\"YuanbaoGUI\"}}";

    std::string resp;
    if (!http_json("POST", "/ilink/bot/get_bot_qrcode?bot_type=3", body,
                   false, resp, 20000)) {
        std::lock_guard<std::mutex> l(mu_);
        login_state_ = "取二维码失败: " + resp.substr(0, 160);
        return false;
    }
    JsonVal r;
    if (!json_parse(resp, r)) {
        std::lock_guard<std::mutex> l(mu_);
        login_state_ = "二维码响应解析失败";
        return false;
    }
    std::string qr = r["qrcode"].asString();
    std::string img = r["qrcode_img_content"].asString();
    if (qr.empty()) {
        std::lock_guard<std::mutex> l(mu_);
        login_state_ = "二维码为空: " + resp.substr(0, 160);
        return false;
    }
    {
        std::lock_guard<std::mutex> l(mu_);
        qrcode_ = qr;
        qrcode_img_ = img;
        login_state_ = "wait";
    }
    std::cout << "[Weixin] 已获取登录二维码，等待扫码\n";

    if (!login_running_.exchange(true)) {
        if (login_th_.joinable()) login_th_.join();
        login_th_ = std::thread([this]() { login_loop(); });
    }
    return true;
}

void WeixinBotChannel::login_loop() {
    int refresh = 0;
    while (login_running_.load()) {
        std::string qr;
        {
            std::lock_guard<std::mutex> l(mu_);
            qr = qrcode_;
        }
        if (qr.empty()) break;

        std::string resp;
        std::string tail = "/ilink/bot/get_qrcode_status?qrcode=" + wx_url_encode(qr);
        {
            std::lock_guard<std::mutex> pl(mu_);
            if (!verify_code_.empty())
                tail += "&verify_code=" + wx_url_encode(verify_code_);
        }
        // 长轮询 35s：请求失败按 wait 继续
        http_json("GET", tail, "", false, resp, 8000);

        JsonVal r;
        std::string st;
        if (!resp.empty() && json_parse(resp, r)) st = r["status"].asString();
        if (st.empty()) st = "wait";

        {
            std::lock_guard<std::mutex> l(mu_);
            login_state_ = st;
        }

        if (st == "confirmed") {
            std::lock_guard<std::mutex> l(mu_);
            cfg_.bot_token = r["bot_token"].asString();
            cfg_.ilink_bot_id = r["ilink_bot_id"].asString();
            cfg_.ilink_user_id = r["ilink_user_id"].asString();
            std::string bu = r["baseurl"].asString();
            if (!bu.empty()) cfg_.baseurl = bu;
            logged_in_ = true;
            login_state_ = "confirmed";
            std::cout << "[Weixin] 扫码登录成功，bot_id=" << cfg_.ilink_bot_id << "\n";
            break;
        }
        if (st == "scaned_but_redirect") {
            std::string rh = r["redirect_host"].asString();
            if (!rh.empty()) {
                std::lock_guard<std::mutex> l(mu_);
                cfg_.baseurl = (rh.find("://") == std::string::npos ? "https://" + rh : rh);
            }
            continue;
        }
        if (st == "expired" || st == "verify_code_blocked") {
            if (++refresh > 3) {
                std::lock_guard<std::mutex> l(mu_);
                login_state_ = "二维码多次过期，请重新点击扫码登录";
                break;
            }
            {
                std::lock_guard<std::mutex> l(mu_);
                qrcode_.clear();
            }
            login_begin();
            continue;
        }
        if (st == "binded_redirect") {
            std::lock_guard<std::mutex> l(mu_);
            login_state_ = "该机器人已绑定其他客户端";
            break;
        }
        if (st.find("need_verifycode") != std::string::npos) {
            std::lock_guard<std::mutex> l(mu_);
            login_state_ = "需要在手机上输入验证数字（暂不支持自动输入）";
        }
    }
    login_running_ = false;
}

void WeixinBotChannel::start_monitor() {
    if (!logged_in_.load()) return;
    if (running_.exchange(true)) return;
    if (monitor_th_.joinable()) monitor_th_.join();
    monitor_th_ = std::thread([this]() { monitor_loop(); });
    std::cout << "[Weixin] 已启动消息长轮询\n";
}

void WeixinBotChannel::monitor_loop() {
    int backoff = 1;
    while (running_.load()) {
        std::string buf;
        {
            std::lock_guard<std::mutex> l(mu_);
            buf = updates_buf_;
        }
        JsonVal body;
        body["get_updates_buf"] = buf;
        JsonVal bi;
        bi["channel_version"] = "2.4.8";
        bi["bot_agent"] = "YuanbaoGUI";
        body["base_info"] = bi;

        std::string resp;
        if (!http_json("POST", "/ilink/bot/getupdates", json_compact(body), true, resp, 8000)) {
            for (int i = 0; i < backoff * 2 && running_.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            if (backoff < 8) backoff *= 2;
            continue;
        }
        backoff = 1;

        JsonVal r;
        if (!json_parse(resp, r)) continue;

        int ret = r["ret"].asInt();
        int ec = r["errcode"].asInt();
        if (ret == -14 || ec == -14) {
            std::cout << "[Weixin] 账号会话暂停一小时（-14）\n";
            for (int i = 0; i < 7200 && running_.load(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        std::string nb = r["get_updates_buf"].asString();
        if (!nb.empty()) {
            std::lock_guard<std::mutex> l(mu_);
            updates_buf_ = nb;
        }

        for (auto& m : r["msgs"].arr) {
            // 只处理用户发来的（message_type=1）
            if (m["message_type"].asInt() != 1) continue;
            std::string from = m["from_user_id"].asString();
            std::string ctx = m["context_token"].asString();
            if (!from.empty() && !ctx.empty()) {
                std::lock_guard<std::mutex> l(mu_);
                ctx_tokens_[from] = ctx;
            }
            msg_count_++;
            std::string text;
            for (auto& it : m["item_list"].arr) {
                if (it["type"].asInt() == 1) text = it["text_item"]["text"].asString();
            }
            std::cout << "[Weixin] 收到消息 from=" << from;
            if (!text.empty()) std::cout << " 内容=" << text.substr(0, 60);
            std::cout << "\n";
            // 记录入站媒体（供 /api/weixin/media + /api/weixin/download 使用）
            for (auto& it : m["item_list"].arr) {
                int itype = it["type"].asInt();
                if (itype != 2 && itype != 3 && itype != 4 && itype != 5) continue;
                JsonVal lm;
                lm["from_user_id"] = from;
                lm["item_type"] = itype;      // 2图 3语音 4文件 5视频
                const char* key = (itype == 2) ? "image_item"
                                : (itype == 3) ? "voice_item"
                                : (itype == 4) ? "file_item" : "video_item";
                JsonVal mi = it[key];
                JsonVal media = mi["media"];
                lm["full_url"] = media["full_url"].asString();
                lm["encrypt_query_param"] = media["encrypt_query_param"].asString();
                std::string aes = mi["aeskey"].asString();      // 图片优先 image_item.aeskey
                if (aes.empty()) aes = media["aes_key"].asString();
                lm["aes_key"] = aes;
                if (itype == 4) lm["file_name"] = mi["file_name"].asString();
                {
                    std::lock_guard<std::mutex> l(mu_);
                    last_media_ = json_compact(lm);
                }
                std::cout << "[Weixin] 收到媒体 item_type=" << itype << " from=" << from << "\n";
                break;
            }
            if (on_message_) on_message_(m);
        }
    }
}

void WeixinBotChannel::stop() {
    running_ = false;
    login_running_ = false;
    if (monitor_th_.joinable()) monitor_th_.join();
    if (login_th_.joinable()) login_th_.join();
}

void WeixinBotChannel::logout() {
    stop();
    std::lock_guard<std::mutex> l(mu_);
    cfg_ = WeixinConfig();
    logged_in_ = false;
    login_state_ = "idle";
    qrcode_.clear();
    qrcode_img_.clear();
    updates_buf_.clear();
    ctx_tokens_.clear();
}

void WeixinBotChannel::restore(const WeixinConfig& c) {
    {
        std::lock_guard<std::mutex> l(mu_);
        cfg_ = c;
        logged_in_ = !c.bot_token.empty();
        login_state_ = c.bot_token.empty() ? "idle" : "已恢复登录";
    }
    if (!c.bot_token.empty()) start_monitor();
}

std::string WeixinBotChannel::media_json() const {
    std::lock_guard<std::mutex> l(mu_);
    return last_media_.empty() ? std::string("{}") : last_media_;
}

std::string WeixinBotChannel::status_json() const {
    std::lock_guard<std::mutex> l(mu_);
    JsonVal v;
    v["channel"] = "weixin";
    v["logged_in"] = logged_in_.load();
    v["running"] = running_.load();
    v["login_state"] = login_state_;
    v["qrcode"] = qrcode_;
    v["qrcode_img"] = qrcode_img_;
    v["bot_id"] = cfg_.ilink_bot_id;
    v["baseurl"] = cfg_.baseurl;
    v["msg_count"] = (double)msg_count_.load();
    return json_compact(v);
}

bool WeixinBotChannel::send_text(const std::string& to_user_id, const std::string& text,
                                 const std::string& context_token) {
    if (to_user_id.empty() || text.empty()) return false;

    JsonVal msg;
    msg["from_user_id"] = "";
    msg["to_user_id"] = to_user_id;
    msg["client_id"] = util::random_hex_id();
    msg["message_type"] = 2;
    msg["message_state"] = 2;
    msg["context_token"] = context_token;
    JsonVal items;
    JsonVal it0;
    it0["type"] = 1;
    JsonVal ti;
    ti["text"] = text;
    it0["text_item"] = ti;
    items[(size_t)0] = it0;
    msg["item_list"] = items;

    JsonVal body;
    body["msg"] = msg;
    JsonVal bi;
    bi["channel_version"] = "2.4.8";
    bi["bot_agent"] = "YuanbaoGUI";
    body["base_info"] = bi;

    std::string resp;
    if (!http_json("POST", "/ilink/bot/sendmessage", json_compact(body), true, resp, 20000)) {
        std::cerr << "[Weixin] 发送失败: " << resp.substr(0, 180) << "\n";
        return false;
    }
    JsonVal r;
    if (json_parse(resp, r) && r["ret"].is_number() && r["ret"].asInt() != 0) {
        std::cerr << "[Weixin] 发送被拒 ret=" << r["ret"].asInt()
                  << " " << r["errmsg"].asString() << "\n";
        return false;
    }
    std::cout << "[Weixin] 已发送 → " << to_user_id << "\n";
    return true;
}

// ── YuanbaoServer 侧封装 ──
bool YuanbaoServer::weixin_login_begin() { return weixin_.login_begin(); }

void YuanbaoServer::weixin_stop() { weixin_.stop(); }

void YuanbaoServer::weixin_logout() {
    weixin_.logout();
    // 清掉内存里的微信凭证并落盘，避免 config.json 里残留旧 bot_token
    config_.weixin = WeixinConfig();
    save_config();
}

bool YuanbaoServer::weixin_send(const std::string& to_user_id, const std::string& text) {
    return weixin_.send_text(to_user_id, text, weixin_.context_for(to_user_id));
}

void YuanbaoServer::sync_weixin_credentials() {
    WeixinConfig wc = weixin_.config_snapshot();
    if (wc.bot_token.empty()) return;
    if (config_.weixin.bot_token == wc.bot_token
        && config_.weixin.ilink_bot_id == wc.ilink_bot_id
        && config_.weixin.baseurl == wc.baseurl
        && config_.weixin.ilink_user_id == wc.ilink_user_id)
        return;
    config_.weixin = wc;
    save_config();
    std::cout << "[Weixin] 登录凭证已写入 config.json\n";
}

std::string YuanbaoServer::weixin_status_json() const { return weixin_.status_json(); }

// ── 微信媒体工具：AES-128-ECB + PKCS#7 + MD5 + 裸 HTTP（要读响应头）──
namespace {

std::string wx_hex(const std::string& bin) {
    static const char* h = "0123456789abcdef";
    std::string o;
    o.reserve(bin.size() * 2);
    for (unsigned char c : bin) { o.push_back(h[c >> 4]); o.push_back(h[c & 15]); }
    return o;
}

std::string wx_unhex(const std::string& hex) {
    std::string o;
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        int a = val(hex[i]), b = val(hex[i + 1]);
        if (a < 0 || b < 0) continue;
        o.push_back((char)((a << 4) | b));
    }
    return o;
}

std::string wx_unb64(const std::string& in) {
    static const std::string tbl =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    int val = 0, bits = 0;
    for (unsigned char c : in) {
        if (c == '=') break;
        size_t p = tbl.find((char)c);
        if (p == std::string::npos) continue;
        val = (val << 6) | (int)p;
        bits += 6;
        if (bits >= 8) { bits -= 8; o.push_back((char)((val >> bits) & 0xFF)); }
    }
    return o;
}

std::string wx_md5_hex(const std::string& data) {
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    EVP_MD_CTX* c = EVP_MD_CTX_new();
    if (!c) return std::string();
    EVP_DigestInit_ex(c, EVP_md5(), nullptr);
    EVP_DigestUpdate(c, data.data(), data.size());
    EVP_DigestFinal_ex(c, md, &n);
    EVP_MD_CTX_free(c);
    return wx_hex(std::string((char*)md, n));
}

std::string wx_aes_enc(const std::string& key16, const std::string& plain) {
    std::string out;
    if (key16.size() < 16) return out;
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    if (!c) return out;
    if (EVP_EncryptInit_ex(c, EVP_aes_128_ecb(), nullptr,
                           (const unsigned char*)key16.data(), nullptr) != 1) {
        EVP_CIPHER_CTX_free(c);
        return out;
    }
    out.resize(plain.size() + 16);
    int l1 = 0, l2 = 0;
    EVP_EncryptUpdate(c, (unsigned char*)&out[0], &l1,
                      (const unsigned char*)plain.data(), (int)plain.size());
    EVP_EncryptFinal_ex(c, (unsigned char*)&out[0] + l1, &l2);
    EVP_CIPHER_CTX_free(c);
    out.resize((size_t)(l1 + l2));
    return out;
}

std::string wx_aes_dec(const std::string& key16, const std::string& cipher) {
    std::string out;
    if (key16.size() < 16 || cipher.empty() || cipher.size() % 16 != 0) return out;
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    if (!c) return out;
    if (EVP_DecryptInit_ex(c, EVP_aes_128_ecb(), nullptr,
                           (const unsigned char*)key16.data(), nullptr) != 1) {
        EVP_CIPHER_CTX_free(c);
        return out;
    }
    out.resize(cipher.size() + 16);
    int l1 = 0, l2 = 0;
    EVP_DecryptUpdate(c, (unsigned char*)&out[0], &l1,
                      (const unsigned char*)cipher.data(), (int)cipher.size());
    if (EVP_DecryptFinal_ex(c, (unsigned char*)&out[0] + l1, &l2) != 1) {
        out.resize((size_t)l1);
        EVP_CIPHER_CTX_free(c);
        return out;
    }
    EVP_CIPHER_CTX_free(c);
    out.resize((size_t)(l1 + l2));
    return out;
}

// 裸 HTTP：返回 body 并解析响应头（媒体上传需读 x-encrypted-param）
static bool wx_http_raw(const std::string& url, const std::string& method,
                        const std::string& body, const std::string& ctype,
                        std::map<std::string, std::string>& out_hdrs,
                        std::string& out_body, int timeout_ms) {
    std::string u = url;
    bool use_tls = true;
    if (u.find("https://") == 0) u = u.substr(8);
    else if (u.find("http://") == 0) { u = u.substr(7); use_tls = false; }

    std::string hostport = u, path = "/";
    size_t slash = u.find('/');
    if (slash != std::string::npos) { hostport = u.substr(0, slash); path = u.substr(slash); }
    int port = use_tls ? 443 : 80;
    std::string host = hostport;
    size_t colon = hostport.find(':');
    if (colon != std::string::npos) {
        host = hostport.substr(0, colon);
        port = std::atoi(hostport.substr(colon + 1).c_str());
    }

    int fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    yb_platform::set_recv_timeout(fd, timeout_ms);
    yb_platform::set_send_timeout(fd, timeout_ms);

    struct hostent* he = gethostbyname(host.c_str());
    if (!he) { close_socket(fd); return false; }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    memcpy(&addr.sin_addr, he->h_addr, (size_t)he->h_length);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) { close_socket(fd); return false; }

    SSL_CTX* tls_ctx = nullptr;
    SSL* tls = nullptr;
    if (use_tls) {
        tls_ctx = SSL_CTX_new(TLS_client_method());
        if (!tls_ctx) { close_socket(fd); return false; }
        SSL_CTX_set_min_proto_version(tls_ctx, TLS1_2_VERSION);
        SSL_CTX_set_verify(tls_ctx, SSL_VERIFY_NONE, nullptr);
        tls = SSL_new(tls_ctx);
        if (!tls) { SSL_CTX_free(tls_ctx); close_socket(fd); return false; }
        SSL_set_fd(tls, fd);
        SSL_set_tlsext_host_name(tls, host.c_str());
        if (SSL_connect(tls) != 1) {
            SSL_free(tls); SSL_CTX_free(tls_ctx); close_socket(fd);
            return false;
        }
    }

    std::string req = method + " " + path + " HTTP/1.1\r\nHost: " + host + "\r\n";
    req += "Content-Type: " + ctype + "\r\n";
    req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    req += "Connection: close\r\n\r\n";
    req += body;

    bool ok = false;
    size_t off = 0;
    bool wok = true;
    while (off < req.size()) {
        int k = use_tls ? SSL_write(tls, req.data() + off, (int)(req.size() - off))
                        : (int)send(fd, req.data() + off, (int)(req.size() - off), 0);
        if (k <= 0) { wok = false; break; }
        off += (size_t)k;
    }

    if (wok) {
        std::string raw;
        char buf[8192];
        while (true) {
            int n = use_tls ? SSL_read(tls, buf, sizeof(buf))
                            : (int)recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            raw.append(buf, (size_t)n);
            if (raw.size() > 64u * 1024 * 1024) break;
        }
        size_t he_end = raw.find("\r\n\r\n");
        if (he_end != std::string::npos) {
            std::string headers = raw.substr(0, he_end);
            out_body = raw.substr(he_end + 4);
            std::istringstream is(headers);
            std::string line;
            bool first = true;
            int status = 0;
            while (std::getline(is, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (first) {
                    size_t sp = line.find(' ');
                    if (sp != std::string::npos) status = std::atoi(line.substr(sp + 1).c_str());
                    first = false;
                    continue;
                }
                size_t cp = line.find(':');
                if (cp == std::string::npos) continue;
                std::string k = line.substr(0, cp), v = line.substr(cp + 1);
                while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
                std::string kl;
                for (char ch : k) kl.push_back((char)std::tolower((unsigned char)ch));
                out_hdrs[kl] = v;
            }
            ok = (status >= 200 && status < 300);
        }
    }

    if (use_tls) { SSL_shutdown(tls); SSL_free(tls); SSL_CTX_free(tls_ctx); }
    close_socket(fd);
    return ok;
}

} // namespace

// ── 微信：媒体上传发送（getuploadurl → AES 加密 → CDN → sendmessage）──
bool WeixinBotChannel::send_media(const std::string& to_user_id, const std::string& file_path,
                                  int media_type, const std::string& context_token,
                                  std::string& err) {
    if (to_user_id.empty() || file_path.empty()) { err = "参数为空"; return false; }

    std::ifstream f(file_path.c_str(), std::ios::binary);
    if (!f.is_open()) { err = "无法读取文件: " + file_path; return false; }
    std::string plain((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    f.close();
    if (plain.empty()) { err = "文件为空"; return false; }

    const std::string md5 = wx_md5_hex(plain);
    std::string aes_key = util::random_id(16);
    aes_key.resize(16, 'k');
    const size_t filesize = plain.size() + (16 - plain.size() % 16);
    const std::string filekey = util::random_hex_id();

    JsonVal bi;
    bi["channel_version"] = "2.4.8";
    bi["bot_agent"] = "YuanbaoGUI";

    JsonVal up;
    up["filekey"] = filekey;
    up["media_type"] = media_type;
    up["to_user_id"] = to_user_id;
    up["rawsize"] = (double)plain.size();
    up["rawfilemd5"] = md5;
    up["filesize"] = (double)filesize;
    up["no_need_thumb"] = true;
    up["aeskey"] = wx_hex(aes_key);
    up["base_info"] = bi;

    std::string resp;
    if (!http_json("POST", "/ilink/bot/getuploadurl", json_compact(up), true, resp, 25000)) {
        err = "getuploadurl 失败: " + resp.substr(0, 160);
        return false;
    }
    JsonVal r;
    if (!json_parse(resp, r)) { err = "getuploadurl 响应解析失败"; return false; }

    std::string url = r["upload_full_url"].asString();
    if (url.empty()) {
        std::string param = r["upload_param"].asString();
        if (param.empty()) { err = "服务端未返回上传地址: " + resp.substr(0, 160); return false; }
        std::string cdn = cfg_.cdn;
        if (cdn.empty()) cdn = "https://novac2c.cdn.weixin.qq.com/c2c";
        url = cdn + "/upload?encrypted_query_param=" + wx_url_encode(param)
              + "&filekey=" + wx_url_encode(filekey);
        std::cout << "[Weixin] 未返回 upload_full_url，使用 CDN 兜底地址\n";
    }

    const std::string cipher = wx_aes_enc(aes_key, plain);
    if (cipher.empty()) { err = "AES 加密失败"; return false; }

    std::string enc_param;
    for (int attempt = 1; attempt <= 3; ++attempt) {
        std::map<std::string, std::string> hdrs;
        std::string upbody;
        bool ok = wx_http_raw(url, "POST", cipher, "application/octet-stream", hdrs, upbody, 60000);
        auto it = hdrs.find("x-encrypted-param");
        if (ok && it != hdrs.end() && !it->second.empty()) { enc_param = it->second; break; }
        if (!ok && attempt >= 3) {
            err = "CDN 上传失败（HTTP 非 2xx 或缺 x-encrypted-param）";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300 * attempt));
    }
    if (enc_param.empty()) { err = "未取得 x-encrypted-param"; return false; }

    JsonVal media;
    media["encrypt_query_param"] = enc_param;
    media["aes_key"] = wx_b64(wx_hex(aes_key));     // hex 字符串的 base64
    media["encrypt_type"] = 1;

    std::string fname = file_path;
    size_t sep = fname.find_last_of("/\\");
    if (sep != std::string::npos) fname = fname.substr(sep + 1);

    JsonVal item;
    // ⚠️ 两套枚举不同，必须映射：
    //   getuploadurl.media_type : 1图片 2视频 3文件 4语音
    //   MessageItem.type        : 1文本 2图片 3语音 4文件 5视频
    const int item_type = (media_type == 1) ? 2 : ((media_type == 2) ? 5 : 4);
    item["type"] = item_type;
    if (media_type == 1) {
        JsonVal img;
        img["mid_size"] = (double)cipher.size();
        img["media"] = media;
        item["image_item"] = img;
    } else if (media_type == 2) {
        JsonVal vid;
        vid["video_size"] = (double)cipher.size();
        vid["media"] = media;
        item["video_item"] = vid;
    } else {
        JsonVal fi;
        fi["file_name"] = fname;
        fi["len"] = std::to_string(plain.size());
        fi["media"] = media;
        item["file_item"] = fi;
    }

    JsonVal msg;
    msg["from_user_id"] = "";
    msg["to_user_id"] = to_user_id;
    msg["client_id"] = util::random_hex_id();
    msg["message_type"] = 2;
    msg["message_state"] = 2;
    msg["context_token"] = context_token;
    JsonVal items;
    items[(size_t)0] = item;
    msg["item_list"] = items;

    JsonVal sb;
    sb["msg"] = msg;
    sb["base_info"] = bi;

    std::string sresp;
    if (!http_json("POST", "/ilink/bot/sendmessage", json_compact(sb), true, sresp, 25000)) {
        err = "sendmessage 失败: " + sresp.substr(0, 160);
        return false;
    }
    JsonVal sr;
    if (json_parse(sresp, sr) && sr["ret"].is_number() && sr["ret"].asInt() != 0) {
        err = "sendmessage 被拒 ret=" + std::to_string(sr["ret"].asInt())
              + " " + sr["errmsg"].asString();
        return false;
    }
    std::cout << "[Weixin] 已发送媒体(" << media_type << ") → " << to_user_id << "\n";
    return true;
}

// ── 微信：媒体下载解密 ──
bool WeixinBotChannel::download_media(const std::string& full_url,
                                      const std::string& encrypt_query_param,
                                      const std::string& aes_key_b64_or_hex,
                                      const std::string& save_path, std::string& err) {
    std::string url = full_url;
    if (url.empty()) {
        if (encrypt_query_param.empty()) { err = "缺少下载地址"; return false; }
        std::string cdn = cfg_.cdn;
        if (cdn.empty()) cdn = "https://novac2c.cdn.weixin.qq.com/c2c";
        url = cdn + "/download?encrypted_query_param=" + wx_url_encode(encrypt_query_param);
    }

    std::map<std::string, std::string> hdrs;
    std::string data;
    if (!wx_http_raw(url, "GET", "", "application/octet-stream", hdrs, data, 60000)) {
        err = "下载失败";
        return false;
    }
    if (data.empty()) { err = "下载内容为空"; return false; }

    std::string key;
    if (aes_key_b64_or_hex.size() == 32) {
        key = wx_unhex(aes_key_b64_or_hex);
    } else if (!aes_key_b64_or_hex.empty()) {
        std::string dec = wx_unb64(aes_key_b64_or_hex);
        if (dec.size() == 16) key = dec;
        else if (dec.size() == 32) key = wx_unhex(dec);
    }
    if (key.size() == 16 && data.size() % 16 == 0) {
        std::string plain = wx_aes_dec(key, data);
        if (!plain.empty()) data = plain;
    }

    std::ofstream ofs(save_path.c_str(), std::ios::binary);
    if (!ofs.is_open()) { err = "无法写入: " + save_path; return false; }
    ofs.write(data.data(), (std::streamsize)data.size());
    ofs.close();
    std::cout << "[Weixin] 媒体已保存 " << save_path << " (" << data.size() << " 字节)\n";
    return true;
}

// ── 微信：typing ──
bool WeixinBotChannel::set_typing(const std::string& to_user_id, bool on) {
    if (to_user_id.empty()) return false;
    std::string host, token, ticket;
    {
        std::lock_guard<std::mutex> l(mu_);
        host = host_of();
        token = cfg_.bot_token;
        ticket = typing_ticket_;
    }
    if (token.empty()) return false;

    std::map<std::string, std::string> hdrs;
    hdrs["iLink-App-Id"] = "bot";
    hdrs["iLink-App-ClientVersion"] = "132104";
    hdrs["AuthorizationType"] = "ilink_bot_token";
    hdrs["Authorization"] = "Bearer " + token;

    JsonVal bi;
    bi["channel_version"] = "2.4.8";
    bi["bot_agent"] = "YuanbaoGUI";

    if (ticket.empty()) {
        JsonVal body;
        body["ilink_user_id"] = to_user_id;
        body["base_info"] = bi;
        std::string resp;
        if (https_request("POST", host, 443, "/ilink/bot/getconfig?_cradle_hostname=g",
                          json_compact(body), "application/json", hdrs, resp, 15000) / 100 == 2) {
            JsonVal r;
            if (json_parse(resp, r) && r["ret"].asInt() == 0) {
                ticket = r["typing_ticket"].asString();
                std::lock_guard<std::mutex> l(mu_);
                typing_ticket_ = ticket;
            }
        }
    }
    if (ticket.empty()) return false;

    JsonVal body;
    body["ilink_user_id"] = to_user_id;
    body["typing_ticket"] = ticket;
    body["status"] = on ? 1 : 2;
    body["base_info"] = bi;

    std::string resp;
    int code = https_request("POST", host, 443, "/ilink/bot/sendtyping?_cradle_hostname=g",
                             json_compact(body), "application/json", hdrs, resp, 15000);
    return code / 100 == 2;
}

// ── 微信：实名绑定 ──
bool WeixinBotChannel::realname_auth_url(std::string& auth_url, std::string& ticket,
                                         std::string& err) {
    std::map<std::string, std::string> hdrs;
    hdrs["Accept"] = "application/json";
    std::string resp;
    int code = https_request("GET", "weixin110.qq.com", 443,
                            "/security/acct/botrealnameverifycgi?step=get_auth_url&plugin_version=2.4.8",
                            "", "application/json", hdrs, resp, 10000);
    if (code / 100 != 2) { err = "HTTP " + std::to_string(code); return false; }
    JsonVal r;
    if (!json_parse(resp, r)) { err = "响应非 JSON"; return false; }
    JsonVal data = r;
    if (!r["data"].obj.empty()) data = r["data"];
    ticket = data["bot_spam_ticket"].asString();
    auth_url = data["auth_url"].asString();
    if (ticket.empty() || auth_url.empty()) { err = "缺少 ticket/auth_url"; return false; }
    return true;
}

int WeixinBotChannel::realname_query(const std::string& ticket) {
    if (ticket.empty()) return 2;
    std::map<std::string, std::string> hdrs;
    hdrs["Accept"] = "application/json";
    std::string resp;
    int code = https_request("GET", "weixin110.qq.com", 443,
                            "/security/acct/botrealnameverifycgi?step=query_auth_result&bot_spam_ticket="
                            + wx_url_encode(ticket),
                            "", "application/json", hdrs, resp, 10000);
    if (code / 100 != 2) return 0;
    JsonVal r;
    if (!json_parse(resp, r)) return 0;
    JsonVal data = r;
    if (!r["data"].obj.empty()) data = r["data"];
    if (data["auth_status"].is_number()) return data["auth_status"].asInt();
    std::string s = data["auth_status"].asString();
    return s.empty() ? 0 : std::atoi(s.c_str());
}

void WeixinBotChannel::submit_verify_code(const std::string& code) {
    std::lock_guard<std::mutex> l(mu_);
    verify_code_ = code;
    std::cout << "[Weixin] 已提交验证码（下次轮询携带）\n";
}

// ── YuanbaoServer 侧封装 ──
bool YuanbaoServer::weixin_send_media(const std::string& to_user_id, const std::string& file_path,
                                      int media_type, std::string& err) {
    return weixin_.send_media(to_user_id, file_path, media_type,
                              weixin_.context_for(to_user_id), err);
}

bool YuanbaoServer::weixin_download_media(const std::string& full_url, const std::string& param,
                                          const std::string& aes_key, const std::string& save_path,
                                          std::string& err) {
    return weixin_.download_media(full_url, param, aes_key, save_path, err);
}

bool YuanbaoServer::weixin_typing(const std::string& to_user_id, bool on) {
    return weixin_.set_typing(to_user_id, on);
}

bool YuanbaoServer::weixin_realname_auth(std::string& auth_url, std::string& ticket,
                                         std::string& err) {
    return weixin_.realname_auth_url(auth_url, ticket, err);
}

int YuanbaoServer::weixin_realname_query(const std::string& ticket) {
    return weixin_.realname_query(ticket);
}

std::string YuanbaoServer::weixin_media_json() const { return weixin_.media_json(); }

void YuanbaoServer::weixin_submit_pin(const std::string& code) { weixin_.submit_verify_code(code); }

// =====================================================================
//  多平台入站消息存储（QQ / 微信）
// =====================================================================
void YuanbaoServer::append_channel_message(const ChannelMessage& m) {
    std::lock_guard<std::mutex> l(channel_msgs_mu_);
    channel_msgs_.push_back(m);
    if (channel_msgs_.size() > 3000)
        channel_msgs_.erase(channel_msgs_.begin(), channel_msgs_.begin() + 1000);
}

std::string YuanbaoServer::channel_conversations_json(const std::string& channel) const {
    std::lock_guard<std::mutex> l(channel_msgs_mu_);
    JsonVal arr;
    std::map<std::string, std::pair<std::string, JsonVal>> seen;   // peer -> (最后一条文本, 条目)
    std::map<std::string, int> counts;
    for (auto& m : channel_msgs_) {
        if (!channel.empty() && m.channel != channel) continue;
        counts[m.peer]++;
        std::string last = m.text.empty() ? m.media_hint : m.text;
        if (last.size() > 60) last = last.substr(0, 60);
        JsonVal item;
        item["peer"] = m.peer;
        item["sender"] = m.sender;
        item["last"] = last;
        item["ts"] = m.ts;
        item["channel"] = m.channel;
        // QQ：事件名含 GROUP 表示群会话（发消息要走 group_openid），否则为单聊
        item["is_group"] = (m.channel == "qqbot")
                           ? (m.event.find("GROUP") != std::string::npos)
                           : false;
        seen[m.peer] = std::make_pair(last, item);
    }
    size_t i = 0;
    for (auto& kv : seen) {
        JsonVal it = kv.second.second;
        it["count"] = (double)counts[kv.first];
        arr[i++] = it;
    }
    JsonVal out;
    out["conversations"] = arr;
    return json_compact(out);
}

std::string YuanbaoServer::channel_messages_json(const std::string& channel,
                                                 const std::string& peer, int limit) const {
    std::lock_guard<std::mutex> l(channel_msgs_mu_);
    if (limit <= 0 || limit > 500) limit = 100;
    std::vector<const ChannelMessage*> hit;
    for (auto& m : channel_msgs_) {
        if (!channel.empty() && m.channel != channel) continue;
        if (!peer.empty() && m.peer != peer) continue;
        hit.push_back(&m);
    }
    if ((int)hit.size() > limit) hit.erase(hit.begin(), hit.end() - limit);
    JsonVal arr;
    size_t i = 0;
    for (auto* m : hit) {
        JsonVal it;
        it["channel"] = m->channel;
        it["peer"] = m->peer;
        it["sender"] = m->sender;
        it["text"] = m->text;
        it["media_hint"] = m->media_hint;
        it["event"] = m->event;
        it["ts"] = m->ts;
        it["item_type"] = (double)m->item_type;
        arr[i++] = it;
    }
    JsonVal out;
    out["messages"] = arr;
    return json_compact(out);
}

// 注册 QQ / 微信 的入站消息回调（写入通道消息表）
void YuanbaoServer::register_channel_callbacks() {
    qqbot_.set_message_handler([this](const std::string& ev, const JsonVal& d) {
        ChannelMessage m;
        m.channel = "qqbot";
        m.event = ev;
        m.peer = d["group_openid"].asString();
        if (m.peer.empty()) m.peer = d["author"]["user_openid"].asString();
        m.sender = d["author"]["username"].asString();
        if (m.sender.empty()) m.sender = d["author"]["id"].asString();
        m.text = d["content"].asString();
        // 群消息 content 常带 "<@!xxx> " 之类的 @ 前缀，去掉
        if (!m.text.empty() && m.text[0] == '<') {
            size_t p = m.text.find("> ");
            if (p != std::string::npos && p < 40) m.text = m.text.substr(p + 2);
        }
        m.ts = util::time_iso();
        append_channel_message(m);
    });

    weixin_.set_message_handler([this](const JsonVal& m) {
        ChannelMessage cm;
        cm.channel = "weixin";
        cm.peer = m["from_user_id"].asString();
        cm.sender = cm.peer;
        cm.ts = util::time_iso();
        for (auto& it : m["item_list"].arr) {
            int t = it["type"].asInt();
            if (t == 1) {
                cm.text += it["text_item"]["text"].asString();
            } else if (t == 2) {
                cm.item_type = 2; cm.media_hint = "[图片]";
            } else if (t == 3) {
                cm.item_type = 3; cm.media_hint = "[语音]";
            } else if (t == 4) {
                cm.item_type = 4;
                cm.media_hint = "[文件] " + it["file_item"]["file_name"].asString();
            } else if (t == 5) {
                cm.item_type = 5; cm.media_hint = "[视频]";
            }
        }
        append_channel_message(cm);
    });
}


// =====================================================================
//  Qt GUI 入口（原 main.cpp，已并入本文件）
//  说明：本文件是唯一编译实现段的翻译单元（CMake 对 main.cpp 单独定义
//        YUANBAO_IMPLEMENTATION）；QtApi.cpp / AppRuntime.cpp 只 include 它拿声明。
// =====================================================================

#include <QCoreApplication>

#ifdef mkdir
#undef mkdir
#endif
#ifdef unlink
#undef unlink
#endif
#ifdef opendir
#undef opendir
#endif
#ifdef readdir
#undef readdir
#endif
#ifdef closedir
#undef closedir
#endif
#ifdef dirent
#undef dirent
#endif
#ifdef DIR
#undef DIR
#endif
#ifdef localtime_r
#undef localtime_r
#endif
#ifdef chdir
#undef chdir
#endif

#ifndef YUANBAO_NO_OPENSSL
#include <openssl/ssl.h>
#endif

#include <cstdio>

#include "AppRuntime.h"
#include "QtApi.h"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickStyle>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QString>
#include <QStringList>
#include <QUrl>

#ifdef _WIN32
#include <windows.h>
#endif

// GUI 子系统下没有控制台，fprintf 看不到。致命错误改用系统 MessageBox 提示。
// 使用宽字符版本（MessageBoxW），避免 UTF-8 字节被按 ANSI 解释导致中文乱码。
static void fatalBox(const QString& msg) {
#ifdef _WIN32
    const std::wstring wmsg = msg.toStdWString();
    const std::wstring wtitle = QStringLiteral("元宝 Bot GUI").toStdWString();
    MessageBoxW(nullptr, wmsg.c_str(), wtitle.c_str(), MB_OK | MB_ICONERROR);
#else
    fprintf(stderr, "FATAL: %s\n", msg.toUtf8().constData());
#endif
}

// QML / Qt 日志落盘：GUI 模式下 stderr 不可见，写入 exe 同目录 qt_error.log 便于排查。
static void qtLogHandler(QtMsgType type, const QMessageLogContext&, const QString& msg) {
    static const char* levels[] = {"DEBUG", "WARN", "CRIT", "FATAL", "INFO"};
    const char* lv = (type >= 0 && type <= 4) ? levels[type] : "LOG";
    QFile f(QCoreApplication::applicationDirPath() + QStringLiteral("/qt_error.log"));
    if (!f.open(QIODevice::Append | QIODevice::Text)) return;
    f.write(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss ")).toUtf8());
    f.write(lv);
    f.write(" ");
    f.write(msg.toUtf8());
    f.write("\n");
}

int main(int argc, char* argv[]) {
    // 初始化网络栈（Windows Winsock）
    if (!yb_platform::net_init()) {
        fatalBox(QStringLiteral("网络初始化失败"));
        return 1;
    }

#ifndef YUANBAO_NO_OPENSSL
    OPENSSL_init_ssl(OPENSSL_INIT_LOAD_SSL_STRINGS | OPENSSL_INIT_LOAD_CRYPTO_STRINGS, nullptr);
#endif

    // 界面使用 Qt 内置的 Material 样式（纯 QML 实现 → Windows/Linux/macOS/Android/iOS 全平台可用；
    // 注意 Fusion 仅桌面、Windows/FluentWinUI3 仅 Windows、macOS 仅 macOS，都不跨平台）。
    // 阴影(elevation)与水波纹(ripple)在 QML 侧关闭，保持「纯色 + 圆角」的极简取向。
    QQuickStyle::setStyle(QStringLiteral("Material"));

    // 使用 QGuiApplication（纯 Qt Quick，跨平台：桌面与 Android/iOS 通用）。
    // 注意：不要用 QApplication —— QtWidgets 在 Android/iOS 官方发行版中不存在，
    // 引入它会把程序锁死在桌面端。文件选择由 QML 的 QtQuick.Dialogs.FileDialog 完成
    // （Windows 走系统对话框，Android 自动走 SAF 存储访问框架）。
    QGuiApplication app(argc, argv);
    app.setApplicationName("YuanbaoGUI");
    app.setOrganizationName("Yuanbao");
    app.setApplicationVersion("0.0.1");

    // Qt/QML 日志落盘（GUI 模式下 stderr 不可见）
    qInstallMessageHandler(qtLogHandler);

    Q_UNUSED(argc);
    Q_UNUSED(argv);

    AppRuntime runtime;
    runtime.setEmbeddedMode(true);

    QString err;
    if (!runtime.prepare(&err)) {
        fatalBox(QStringLiteral("运行环境准备失败：%1").arg(err));
        yb_platform::net_cleanup();
        return 1;
    }

    if (!runtime.startEmbedded()) {
        fatalBox(QStringLiteral("后端初始化失败"));
        yb_platform::net_cleanup();
        return 1;
    }

    // QML ↔ 后端 进程内桥
    QtApi api(runtime.server());

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("api"), &api);

    // 收集 QML 加载错误，便于直接展示（否则只看到空白/黑屏）
    QStringList qmlErrors;
    QObject::connect(&engine, &QQmlApplicationEngine::warnings,
                     [&qmlErrors](const QList<QQmlError>& warnings) {
                         for (const QQmlError& w : warnings) {
                             const QString s = w.toString();
                             qmlErrors << s;
                             qWarning("%s", qPrintable(s));
                         }
                     });

    engine.load(QUrl(QStringLiteral("qrc:/qml/Main.qml")));
    if (engine.rootObjects().isEmpty()) {
        QString detail = qmlErrors.isEmpty()
            ? QStringLiteral("（无详细错误信息，请查看 qt_error.log）")
            : qmlErrors.join(QStringLiteral("\n"));
        fatalBox(QStringLiteral("界面加载失败：\n") + detail);
        runtime.stopServer();
        yb_platform::net_cleanup();
        return 1;
    }

    const int rc = app.exec();

    runtime.stopServer();
    yb_platform::net_cleanup();
    return rc;
}

#endif // YUANBAO_IMPLEMENTATION

#endif // YUANBAO_BACKEND_SINGLE_FILE
