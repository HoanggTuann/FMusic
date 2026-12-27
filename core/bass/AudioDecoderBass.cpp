#include "AudioDecoder.h"
#include "bass.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace {

#ifndef BASS_CTYPE_STREAM_FLAC
#  define BASS_CTYPE_STREAM_FLAC     0x10900
#  define BASS_CTYPE_STREAM_FLAC_OGG 0x10901
#endif
#ifndef BASS_CTYPE_STREAM_ALAC
#  define BASS_CTYPE_STREAM_ALAC     0x10e00
#endif
#ifndef BASS_CTYPE_STREAM_AAC
#  define BASS_CTYPE_STREAM_AAC      0x10b00
#endif
#ifndef BASS_CTYPE_STREAM_MP4
#  define BASS_CTYPE_STREAM_MP4      0x10b01
#endif
#ifndef BASS_CTYPE_STREAM_OPUS
#  define BASS_CTYPE_STREAM_OPUS     0x11200
#endif
#ifndef BASS_CTYPE_STREAM_WV
#  define BASS_CTYPE_STREAM_WV       0x10500
#endif
#ifndef BASS_CTYPE_STREAM_DSD
#  define BASS_CTYPE_STREAM_DSD      0x11700
#endif
#ifndef BASS_TAG_FLAC_PICTURE
#  define BASS_TAG_FLAC_PICTURE      0x12000
#endif

struct BassTagBinary {
    const void* data;
    DWORD length;
};

struct BassFlacPicture {
    DWORD apic;
    const char* mime;
    const char* desc;
    DWORD width;
    DWORD height;
    DWORD depth;
    DWORD colors;
    DWORD length;
    const void* data;
};

std::once_flag g_bassInitOnce;

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trimAscii(std::string s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n' || s[a] == '\0')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n' || s[b - 1] == '\0')) --b;
    return s.substr(a, b - a);
}

#ifdef _WIN32
std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring w(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], needed);
    return w;
}

std::string exeDirectory() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0) return {};
    std::wstring ws(buf, n);
    auto slash = ws.find_last_of(L"\\/");
    if (slash != std::wstring::npos) ws.resize(slash + 1);
    int len = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), &out[0], len, nullptr, nullptr);
    return out;
}
#endif

void ensureBassInitialized() {
    std::call_once(g_bassInitOnce, []() {
        // Thiết bị "No Sound" (0) giúp decode đa luồng + BASS_ASYNCFILE tốc độ tối đa trên mọi nền tảng
        BASS_Init(0, 44100, 0, nullptr, nullptr);
        BASS_SetConfig(BASS_CONFIG_FLOATDSP, TRUE);
        BASS_SetConfig(BASS_CONFIG_UPDATETHREADS, 2);
        BASS_SetConfig(BASS_CONFIG_BUFFER, 100);
        BASS_SetConfig(BASS_CONFIG_UPDATEPERIOD, 10);
        BASS_SetConfig(BASS_CONFIG_ASYNCFILE_BUFFER, 131072);
        BASS_SetConfig(BASS_CONFIG_SRC, 3); // 16-point Sinc
        BASS_SetConfig(BASS_CONFIG_NET_BUFFER, 4000);
        BASS_SetConfig(BASS_CONFIG_NET_PREBUF, 15);
        BASS_SetConfig(BASS_CONFIG_NET_SEEK, TRUE);
#ifdef __ANDROID__
        BASS_SetConfig(BASS_CONFIG_ANDROID_AAUDIO, TRUE);
#endif
#ifdef _WIN32
        BASS_SetConfig(BASS_CONFIG_WASAPI_PERSIST, TRUE);
        BASS_SetConfig(BASS_CONFIG_UNICODE, TRUE);
        const std::string dir = exeDirectory();
        {
            std::wstring wasapiPath = utf8ToWide(dir + "basswasapi.dll");
            if (!LoadLibraryW(wasapiPath.c_str())) LoadLibraryW(L"basswasapi.dll");
        }
        const char* plugins[] = {
            "bassflac.dll", "bassopus.dll", "bassalac.dll", "basswv.dll", "bassdsd.dll", "bass_aac.dll", "basswebm.dll"
        };
        for (const char* p : plugins) {
            std::wstring wp = utf8ToWide(dir + p);
            if (!BASS_PluginLoad(reinterpret_cast<const char*>(wp.c_str()), BASS_UNICODE)) {
                std::wstring wShort = utf8ToWide(p);
                BASS_PluginLoad(reinterpret_cast<const char*>(wShort.c_str()), BASS_UNICODE);
            }
        }
#elif defined(__ANDROID__)
        const char* plugins[] = {
            "libbassflac.so", "libbassopus.so", "libbassalac.so", "libbasswv.so", "libbassdsd.so", "libbasswebm.so"
        };
        for (const char* p : plugins) {
            BASS_PluginLoad(p, 0);
        }
#elif defined(__APPLE__)
        const char* plugins[] = {
            "bassflac", "bassopus", "basswv", "bassdsd", "basswebm"
        };
        for (const char* p : plugins) {
            if (!BASS_PluginLoad(p, 0)) {
                std::string fwPath = std::string("Frameworks/") + p + ".framework/" + p;
                BASS_PluginLoad(fwPath.c_str(), 0);
            }
        }
#endif
    });
}

bool isUrlPath(const std::string& p) {
    return p.rfind("http://", 0) == 0 || p.rfind("https://", 0) == 0 || p.rfind("ftp://", 0) == 0;
}

std::string codecNameFromCtype(DWORD ctype) {
    switch (ctype) {
    case BASS_CTYPE_STREAM_MP1:      return "MP1";
    case BASS_CTYPE_STREAM_MP2:      return "MP2";
    case BASS_CTYPE_STREAM_MP3:      return "MP3";
    case BASS_CTYPE_STREAM_OGG:      return "OGG";
    case BASS_CTYPE_STREAM_FLAC:
    case BASS_CTYPE_STREAM_FLAC_OGG: return "FLAC";
    case BASS_CTYPE_STREAM_OPUS:     return "OPUS";
    case BASS_CTYPE_STREAM_ALAC:     return "ALAC";
    case BASS_CTYPE_STREAM_AAC:      return "AAC";
    case BASS_CTYPE_STREAM_MP4:      return "MP4";
    case BASS_CTYPE_STREAM_WV:       return "WAVPACK";
    case BASS_CTYPE_STREAM_DSD:      return "DSD";
    case BASS_CTYPE_STREAM_AIFF:     return "AIFF";
    case BASS_CTYPE_STREAM_CA:       return "COREAUDIO";
    case BASS_CTYPE_STREAM_MF:       return "MEDIA";
    case BASS_CTYPE_STREAM_AM:       return "ANDROID";
    default:
        if ((ctype & 0xFFFF0000) == BASS_CTYPE_STREAM_WAV ||
            ctype == BASS_CTYPE_STREAM_WAV_PCM ||
            ctype == BASS_CTYPE_STREAM_WAV_FLOAT) {
            return "WAV";
        }
        return "BASS";
    }
}

std::string detectCodecName(DWORD ctype, const std::string& utf8Path) {
    std::string base = codecNameFromCtype(ctype);
    if (base != "COREAUDIO" && base != "MEDIA" && base != "ANDROID" && base != "MP4" && base != "BASS") {
        return base;
    }
    std::string clean = utf8Path;
    auto q = clean.find('?');
    if (q != std::string::npos) clean.erase(q);
    auto dot = clean.find_last_of('.');
    std::string ext = (dot == std::string::npos) ? std::string() : toLowerAscii(clean.substr(dot + 1));

    if (ext == "flac") return "FLAC";
    if (ext == "alac") return "ALAC";
    if (ext == "aac")  return "AAC";
    if (ext == "mp3")  return "MP3";
    if (ext == "opus") return "OPUS";
    if (ext == "ogg")  return "OGG";
    if (ext == "wav")  return "WAV";
    if (ext == "aiff" || ext == "aif") return "AIFF";
    if (ext == "wv")   return "WAVPACK";
    if (ext == "dsf" || ext == "dff") return "DSD";
    if (ext == "wma")  return "WMA";
    if (ext == "ape")  return "APE";
    if (ext == "webm") return "OPUS";
    if (ext == "m4a" || ext == "mp4") {
        std::ifstream f(utf8Path, std::ios::binary);
        if (f) {
            std::string buf(4096, '\0');
            f.read(&buf[0], 4096);
            buf.resize(static_cast<size_t>(f.gcount()));
            if (buf.find("alac") != std::string::npos) return "ALAC";
        }
        return "AAC";
    }
    return base == "COREAUDIO" ? "AAC" : base;
}

std::string filenameStem(const std::string& p) {
    auto slash = p.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? p : p.substr(slash + 1);
    auto q = base.find('?');
    if (q != std::string::npos) base.erase(q);
    auto dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string decodeId3Text(const uint8_t* data, size_t len) {
    if (!data || len == 0) return {};
    uint8_t enc = data[0];
    const uint8_t* p = data + 1;
    size_t n = len - 1;
    if (enc == 3) { // UTF-8
        return trimAscii(std::string(reinterpret_cast<const char*>(p), n));
    }
    if (enc == 0) { // ISO-8859-1
        std::string out;
        for (size_t i = 0; i < n && p[i] != 0; ++i) appendUtf8(out, p[i]);
        return trimAscii(out);
    }
    if (enc == 1 || enc == 2) { // UTF-16
        bool le = (enc == 1);
        if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) { le = true; p += 2; n -= 2; }
        else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) { le = false; p += 2; n -= 2; }
        std::string out;
        for (size_t i = 0; i + 1 < n; i += 2) {
            uint16_t ch = le ? (uint16_t(p[i]) | (uint16_t(p[i + 1]) << 8))
                             : ((uint16_t(p[i]) << 8) | uint16_t(p[i + 1]));
            if (ch == 0) break;
            if (ch >= 0xD800 && ch <= 0xDBFF && i + 3 < n) {
                uint16_t lo = le ? (uint16_t(p[i + 2]) | (uint16_t(p[i + 3]) << 8))
                                 : ((uint16_t(p[i + 2]) << 8) | uint16_t(p[i + 3]));
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    uint32_t cp = 0x10000u + (((uint32_t(ch - 0xD800)) << 10) | uint32_t(lo - 0xDC00));
                    appendUtf8(out, cp);
                    i += 2;
                    continue;
                }
            }
            appendUtf8(out, ch);
        }
        return trimAscii(out);
    }
    return {};
}

void parseId3v2(const uint8_t* raw, TrackInfo& info, std::vector<uint8_t>* coverOut) {
    if (!raw) return;
    if (raw[0] != 'I' || raw[1] != 'D' || raw[2] != '3') return;
    uint8_t verMajor = raw[3];
    uint8_t flags = raw[5];
    uint32_t tagSize = ((uint32_t(raw[6]) & 0x7F) << 21) |
                       ((uint32_t(raw[7]) & 0x7F) << 14) |
                       ((uint32_t(raw[8]) & 0x7F) << 7)  |
                       (uint32_t(raw[9]) & 0x7F);
    size_t pos = 10;
    size_t end = 10 + tagSize;
    if (flags & 0x40) { // extended header
        if (pos + 4 > end) return;
        uint32_t extSz = (verMajor == 4)
            ? (((uint32_t(raw[pos]) & 0x7F) << 21) | ((uint32_t(raw[pos + 1]) & 0x7F) << 14) |
               ((uint32_t(raw[pos + 2]) & 0x7F) << 7) | (uint32_t(raw[pos + 3]) & 0x7F))
            : ((uint32_t(raw[pos]) << 24) | (uint32_t(raw[pos + 1]) << 16) |
               (uint32_t(raw[pos + 2]) << 8) | uint32_t(raw[pos + 3]));
        pos += (verMajor == 4) ? extSz : (extSz + 4);
    }

    while (pos + 10 <= end && raw[pos] != 0) {
        char id[5] = { static_cast<char>(raw[pos]), static_cast<char>(raw[pos + 1]),
                       static_cast<char>(raw[pos + 2]), static_cast<char>(raw[pos + 3]), '\0' };
        uint32_t fsz = (verMajor == 4)
            ? (((uint32_t(raw[pos + 4]) & 0x7F) << 21) | ((uint32_t(raw[pos + 5]) & 0x7F) << 14) |
               ((uint32_t(raw[pos + 6]) & 0x7F) << 7) | (uint32_t(raw[pos + 7]) & 0x7F))
            : ((uint32_t(raw[pos + 4]) << 24) | (uint32_t(raw[pos + 5]) << 16) |
               (uint32_t(raw[pos + 6]) << 8) | uint32_t(raw[pos + 7]));
        pos += 10;
        if (fsz == 0 || pos + fsz > end) break;
        const uint8_t* fdata = raw + pos;

        if (std::strcmp(id, "TIT2") == 0 && info.title.empty()) info.title = decodeId3Text(fdata, fsz);
        else if (std::strcmp(id, "TPE1") == 0 && info.artist.empty()) info.artist = decodeId3Text(fdata, fsz);
        else if (std::strcmp(id, "TALB") == 0 && info.album.empty()) info.album = decodeId3Text(fdata, fsz);
        else if (std::strcmp(id, "USLT") == 0 && info.lyrics.empty() && fsz > 4) {
            uint8_t enc = fdata[0];
            size_t off = 4; // enc + 3-byte lang
            if (enc == 1 || enc == 2) {
                while (off + 1 < fsz && !(fdata[off] == 0 && fdata[off + 1] == 0)) off += 2;
                off += 2;
            } else {
                while (off < fsz && fdata[off] != 0) ++off;
                ++off;
            }
            if (off < fsz) {
                std::vector<uint8_t> tmp(1 + (fsz - off));
                tmp[0] = enc;
                std::memcpy(&tmp[1], fdata + off, fsz - off);
                info.lyrics = decodeId3Text(tmp.data(), tmp.size());
            }
        } else if (std::strcmp(id, "APIC") == 0 && coverOut && coverOut->empty() && fsz > 4) {
            uint8_t enc = fdata[0];
            size_t off = 1;
            while (off < fsz && fdata[off] != 0) ++off; // MIME
            ++off;
            if (off < fsz) ++off; // picture type
            if (enc == 1 || enc == 2) {
                while (off + 1 < fsz && !(fdata[off] == 0 && fdata[off + 1] == 0)) off += 2;
                off += 2;
            } else {
                while (off < fsz && fdata[off] != 0) ++off;
                ++off;
            }
            if (off < fsz) {
                coverOut->assign(fdata + off, fdata + fsz);
            }
        }
        pos += fsz;
    }
}

void parseNullSeparatedTags(const char* tags, TrackInfo& info) {
    if (!tags) return;
    while (*tags) {
        std::string item(tags);
        auto eq = item.find('=');
        if (eq != std::string::npos) {
            std::string k = toLowerAscii(item.substr(0, eq));
            std::string v = trimAscii(item.substr(eq + 1));
            if ((k == "title" || k == "\xc2\xa9" "nam") && info.title.empty()) info.title = v;
            else if ((k == "artist" || k == "albumartist" || k == "\xc2\xa9" "art") && info.artist.empty()) info.artist = v;
            else if ((k == "album" || k == "\xc2\xa9" "alb") && info.album.empty()) info.album = v;
            else if ((k == "lyrics" || k == "unsyncedlyrics" || k == "\xc2\xa9" "lyr") && info.lyrics.empty()) info.lyrics = v;
        }
        tags += item.size() + 1;
    }
}

void readMetaFromChannel(HSTREAM ch, const std::string& utf8Path, TrackInfo& info, std::vector<uint8_t>* coverOut) {
    info = TrackInfo{};
    BASS_CHANNELINFO ci{};
    if (BASS_ChannelGetInfo(ch, &ci)) {
        info.sampleRate = static_cast<int>(ci.freq);
        info.channels = static_cast<int>(ci.chans);
        info.bitsPerSample = static_cast<int>(ci.origres);
        info.codecName = detectCodecName(ci.ctype, utf8Path);
    }
    QWORD byteLen = BASS_ChannelGetLength(ch, BASS_POS_BYTE);
    if (byteLen != static_cast<QWORD>(-1)) {
        info.duration = BASS_ChannelBytes2Seconds(ch, byteLen);
        if (info.duration < 0.0) info.duration = 0.0;
    }

    if (const char* id3v2 = BASS_ChannelGetTags(ch, BASS_TAG_ID3V2)) {
        parseId3v2(reinterpret_cast<const uint8_t*>(id3v2), info, coverOut);
    }
    parseNullSeparatedTags(BASS_ChannelGetTags(ch, BASS_TAG_OGG), info);
    parseNullSeparatedTags(BASS_ChannelGetTags(ch, BASS_TAG_APE), info);
    parseNullSeparatedTags(BASS_ChannelGetTags(ch, BASS_TAG_MP4), info);

    if (const auto* id3 = reinterpret_cast<const TAG_ID3*>(BASS_ChannelGetTags(ch, BASS_TAG_ID3))) {
        if (info.title.empty())  info.title  = trimAscii(std::string(id3->title, 30));
        if (info.artist.empty()) info.artist = trimAscii(std::string(id3->artist, 30));
        if (info.album.empty())  info.album  = trimAscii(std::string(id3->album, 30));
    }

    if (coverOut && coverOut->empty()) {
        if (const auto* pic = reinterpret_cast<const BassFlacPicture*>(BASS_ChannelGetTags(ch, BASS_TAG_FLAC_PICTURE))) {
            if (pic->data && pic->length > 0) {
                const auto* b = static_cast<const uint8_t*>(pic->data);
                coverOut->assign(b, b + pic->length);
            }
        }
    }
    if (coverOut && coverOut->empty()) {
        if (const auto* bin = reinterpret_cast<const BassTagBinary*>(BASS_ChannelGetTags(ch, BASS_TAG_MP4_COVERART))) {
            if (bin->data && bin->length > 0) {
                const auto* b = static_cast<const uint8_t*>(bin->data);
                coverOut->assign(b, b + bin->length);
            }
        }
    }

    if (info.title.empty()) info.title = filenameStem(utf8Path);
}

HSTREAM openBassStream(const std::string& utf8Path) {
    ensureBassInitialized();
    const DWORD flags = BASS_SAMPLE_FLOAT | BASS_STREAM_DECODE;
    if (isUrlPath(utf8Path)) {
        return BASS_StreamCreateURL(utf8Path.c_str(), 0, flags, nullptr, nullptr);
    }
#ifdef _WIN32
    std::wstring wpath = utf8ToWide(utf8Path);
    return BASS_StreamCreateFile(FALSE, wpath.c_str(), 0, 0, flags | BASS_UNICODE | BASS_ASYNCFILE);
#else
    return BASS_StreamCreateFile(FALSE, utf8Path.c_str(), 0, 0, flags | BASS_ASYNCFILE);
#endif
}

} // namespace

AudioDecoder::AudioDecoder(int outRate)
    : outRate_(outRate > 0 ? outRate : 44100) {}

const char* AudioDecoder::backendName() { return "BASS Audio Library"; }

AudioDecoder::~AudioDecoder() { close(); }

bool AudioDecoder::probe(const std::string& utf8Path, TrackInfo& out) {
    out = TrackInfo{};
    HSTREAM ch = openBassStream(utf8Path);
    if (!ch) return false;
    readMetaFromChannel(ch, utf8Path, out, nullptr);
    BASS_StreamFree(ch);
    return true;
}

bool AudioDecoder::open(const std::string& utf8Path, std::string* err) {
    close();
    HSTREAM ch = openBassStream(utf8Path);
    if (!ch) {
        if (err) {
            *err = "BASS error " + std::to_string(BASS_ErrorGetCode()) + " opening " + utf8Path;
        }
        return false;
    }

    bassStream_ = ch;
    readMetaFromChannel(ch, utf8Path, info_, &cover_);

    bassSrcRate_ = info_.sampleRate > 0 ? info_.sampleRate : 44100;
    bassSrcChans_ = std::max(1, info_.channels);
    bassResampPhase_ = 0.0;
    bassPrevFrame_.assign(2, 0.0f);
    return true;
}

void AudioDecoder::close() {
    if (bassStream_) {
        BASS_StreamFree(bassStream_);
        bassStream_ = 0;
    }
    cover_.clear();
    bassPrevFrame_.clear();
    bassRawBuf_.clear();
    info_ = TrackInfo{};
}

int AudioDecoder::readFrames(std::vector<float>& out) {
    out.clear();
    if (!bassStream_) return -1;

    constexpr int kChunkFrames = 2048;
    const size_t rawFloats = static_cast<size_t>(kChunkFrames) * static_cast<size_t>(bassSrcChans_);
    if (bassRawBuf_.size() < rawFloats) bassRawBuf_.resize(rawFloats);

    DWORD gotBytes = BASS_ChannelGetData(
        bassStream_, bassRawBuf_.data(),
        static_cast<DWORD>(rawFloats * sizeof(float)) | BASS_DATA_FLOAT
    );
    if (gotBytes == static_cast<DWORD>(-1)) {
        int code = BASS_ErrorGetCode();
        return (code == BASS_ERROR_ENDED) ? 0 : -1;
    }
    if (gotBytes == 0) return 0;

    const int inFrames = static_cast<int>(gotBytes / (sizeof(float) * static_cast<size_t>(bassSrcChans_)));
    if (inFrames <= 0) return 0;

    // Chuẩn hóa sang stereo float32 interleaved
    std::vector<float> stereo(static_cast<size_t>(inFrames) * 2);
    if (bassSrcChans_ == 2) {
        std::memcpy(stereo.data(), bassRawBuf_.data(), static_cast<size_t>(inFrames) * 2 * sizeof(float));
    } else if (bassSrcChans_ == 1) {
        for (int i = 0; i < inFrames; ++i) {
            float v = bassRawBuf_[static_cast<size_t>(i)];
            stereo[static_cast<size_t>(i) * 2] = v;
            stereo[static_cast<size_t>(i) * 2 + 1] = v;
        }
    } else {
        for (int i = 0; i < inFrames; ++i) {
            const float* src = &bassRawBuf_[static_cast<size_t>(i) * static_cast<size_t>(bassSrcChans_)];
            stereo[static_cast<size_t>(i) * 2] = src[0];
            stereo[static_cast<size_t>(i) * 2 + 1] = src[1];
        }
    }

    if (bassSrcRate_ == outRate_ || bassSrcRate_ <= 0 || outRate_ <= 0) {
        out = std::move(stereo);
        return inFrames;
    }

    // Linear/Hermite SRC tốc độ cao khi tần số gốc khác outRate_
    const double step = static_cast<double>(bassSrcRate_) / static_cast<double>(outRate_);
    const int estOut = static_cast<int>(std::ceil(static_cast<double>(inFrames) / step)) + 4;
    out.reserve(static_cast<size_t>(estOut) * 2);

    while (bassResampPhase_ < static_cast<double>(inFrames)) {
        int i0 = static_cast<int>(std::floor(bassResampPhase_));
        float frac = static_cast<float>(bassResampPhase_ - i0);
        auto sampleAt = [&](int idx, int ch) -> float {
            if (idx < 0) return bassPrevFrame_[static_cast<size_t>(ch)];
            int clamped = std::min(idx, inFrames - 1);
            return stereo[static_cast<size_t>(clamped) * 2 + static_cast<size_t>(ch)];
        };
        for (int ch = 0; ch < 2; ++ch) {
            float s0 = sampleAt(i0, ch);
            float s1 = sampleAt(i0 + 1, ch);
            out.push_back(s0 + (s1 - s0) * frac);
        }
        bassResampPhase_ += step;
    }
    bassResampPhase_ -= static_cast<double>(inFrames);
    bassPrevFrame_[0] = stereo[static_cast<size_t>(inFrames - 1) * 2];
    bassPrevFrame_[1] = stereo[static_cast<size_t>(inFrames - 1) * 2 + 1];

    return static_cast<int>(out.size() / 2);
}

bool AudioDecoder::seek(double seconds) {
    if (!bassStream_) return false;
    QWORD pos = BASS_ChannelSeconds2Bytes(bassStream_, std::max(0.0, seconds));
    if (pos == static_cast<QWORD>(-1)) return false;
    if (!BASS_ChannelSetPosition(bassStream_, pos, BASS_POS_BYTE)) return false;
    bassResampPhase_ = 0.0;
    std::fill(bassPrevFrame_.begin(), bassPrevFrame_.end(), 0.0f);
    return true;
}
