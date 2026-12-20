#include "Equalizer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

static constexpr double kPi = 3.14159265358979323846;

const float Equalizer::kFreqs[Equalizer::kBands] = {31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};
const float Equalizer::kDetailFreqs[Equalizer::kMaxBands] = {
    22, 31, 44, 62, 88, 125, 177, 250, 355, 500,
    710, 1000, 1400, 2000, 2800, 4000, 5600, 8000, 11300, 16000
};

static const char* kClassicLabels[Equalizer::kBands] = {
    "31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"
};
static const char* kDetailLabels[Equalizer::kMaxBands] = {
    "22", "31", "44", "62", "88", "125", "177", "250", "355", "500",
    "710", "1k", "1.4k", "2k", "2.8k", "4k", "5.6k", "8k", "11.3k", "16k"
};

static const char* kNames[Equalizer::kPresetCount] = {
    "Flat", "Bass", "Treble", "Vocal", "Rock", "Pop", "Jazz", "Classical", "Electronic"};

static const float kPresets[Equalizer::kPresetCount][Equalizer::kBands] = {
    {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0},   // Flat
    {  6,  5,  4,  2,  0,  0,  0,  0,  0,  0},   // Bass
    {  0,  0,  0,  0,  0,  1,  2,  4,  5,  6},   // Treble
    { -2, -3, -2,  1,  3,  3,  2,  1,  0, -1},   // Vocal
    {  4,  3,  2,  0, -1, -1,  0,  2,  3,  4},   // Rock
    { -1,  1,  3,  4,  3,  0, -1, -1,  1,  2},   // Pop
    {  3,  2,  1,  2, -2, -2,  0,  1,  2,  3},   // Jazz
    {  4,  3,  2,  2, -1, -1,  0,  2,  3,  4},   // Classical
    {  4,  3,  0, -2, -2,  0,  1,  3,  4,  4},   // Electronic
};

const char* Equalizer::presetName(int i) { return (i >= 0 && i < kPresetCount) ? kNames[i] : ""; }
const float* Equalizer::presetGains(int i) { return kPresets[std::clamp(i, 0, kPresetCount - 1)]; }
const char* Equalizer::bandLabel(int band, int count) {
    if (count > kBands) return (band >= 0 && band < kMaxBands) ? kDetailLabels[band] : "";
    return (band >= 0 && band < kBands) ? kClassicLabels[band] : "";
}

Equalizer::Equalizer(int sampleRate) : sr_(sampleRate) {
    for (auto& g : gains_) g.store(0.f);
}

static void expand10To20(const float* in10, float* out20) {
    out20[0] = std::clamp(in10[0] * 0.85f, -12.f, 12.f);
    for (int i = 0; i < Equalizer::kBands; ++i) {
        out20[2 * i + 1] = std::clamp(in10[i], -12.f, 12.f);
        if (i > 0) out20[2 * i] = std::clamp(0.5f * (in10[i - 1] + in10[i]), -12.f, 12.f);
    }
}

void Equalizer::setBandCount(int count) {
    const int target = (count > kBands) ? kMaxBands : kBands;
    const int cur = bandCount_.load();
    if (target == cur) return;
    if (target == kMaxBands) {
        float g10[kBands];
        for (int i = 0; i < kBands; ++i) g10[i] = gains_[i].load();
        float g20[kMaxBands];
        expand10To20(g10, g20);
        for (int i = 0; i < kMaxBands; ++i) gains_[i].store(g20[i]);
    } else {
        float g10[kBands];
        for (int i = 0; i < kBands; ++i) g10[i] = gains_[2 * i + 1].load();
        for (int i = 0; i < kBands; ++i) gains_[i].store(g10[i]);
        for (int i = kBands; i < kMaxBands; ++i) gains_[i].store(0.f);
    }
    bandCount_.store(target);
    version_.fetch_add(1);
}

void Equalizer::setGain(int band, float db) {
    const int n = bandCount_.load();
    if (band < 0 || band >= n) return;
    gains_[band].store(std::clamp(db, -12.f, 12.f));
    version_.fetch_add(1);
}

float Equalizer::gain(int band) const {
    const int n = bandCount_.load();
    return (band >= 0 && band < n) ? gains_[band].load() : 0.f;
}

void Equalizer::applyPreset(int idx) {
    const float* g = presetGains(idx);
    if (bandCount_.load() > kBands) {
        float g20[kMaxBands];
        expand10To20(g, g20);
        for (int i = 0; i < kMaxBands; ++i) gains_[i].store(g20[i]);
    } else {
        for (int i = 0; i < kBands; ++i) gains_[i].store(g[i]);
    }
    version_.fetch_add(1);
}

// v1.1: cập nhật sample rate an toàn cho audio thread
void Equalizer::setSampleRate(int sr) {
    if (sr <= 0) return;
    sr_.store(sr);
    version_.fetch_add(1);
}

void Equalizer::reset() {
    for (auto& b : bq_) {
        b.z1[0] = b.z1[1] = 0.f;
        b.z2[0] = b.z2[1] = 0.f;
    }
}

// v1.1: lưu preset tùy chỉnh ra tệp JSON
bool Equalizer::savePreset(const std::string& path, const std::string& name) const {
    FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return false;
    const int n = bandCount_.load();

    std::fprintf(f, "{\n");
    std::fprintf(f, "  \"version\": 1,\n");
    std::fprintf(f, "  \"name\": \"%s\",\n", name.c_str());
    std::fprintf(f, "  \"enabled\": %s,\n", enabled_.load() ? "true" : "false");
    std::fprintf(f, "  \"bandCount\": %d,\n", n);
    std::fprintf(f, "  \"gains\": [");
    for (int i = 0; i < n; ++i) {
        std::fprintf(f, "%.4f", gains_[i].load());
        if (i < n - 1) std::fprintf(f, ", ");
    }
    std::fprintf(f, "]\n");
    std::fprintf(f, "}\n");

    std::fclose(f);
    return true;
}

// v1.1/1.3: đọc preset từ tệp JSON (hỗ trợ cả 10 và 20 dải)
bool Equalizer::loadPreset(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return false;

    std::string content;
    {
        char buf[256];
        while (std::fgets(buf, sizeof buf, f)) content += buf;
    }
    std::fclose(f);

    auto findValue = [&](const std::string& key) -> std::string {
        const std::string search = "\"" + key + "\"";
        auto pos = content.find(search);
        if (pos == std::string::npos) return {};
        pos = content.find(':', pos + search.size());
        if (pos == std::string::npos) return {};
        ++pos;
        while (pos < content.size() && (content[pos] == ' ' || content[pos] == '\t')) ++pos;
        size_t end = pos;
        while (end < content.size() && content[end] != ',' && content[end] != '\n' && content[end] != '}') ++end;
        std::string val = content.substr(pos, end - pos);
        if (!val.empty() && val.front() == '"') {
            val.erase(0, 1);
            auto q = val.find('"');
            if (q != std::string::npos) val.erase(q);
        }
        while (!val.empty() && (val.back() == ' ' || val.back() == '\r')) val.pop_back();
        return val;
    };

    customPresetName_ = findValue("name");

    {
        std::string en = findValue("enabled");
        if (en == "true")  enabled_ = true;
        if (en == "false") enabled_ = false;
    }

    float parsed[kMaxBands] = {0};
    int count = 0;
    {
        auto pos = content.find("\"gains\"");
        if (pos != std::string::npos) {
            pos = content.find('[', pos);
            if (pos != std::string::npos) {
                auto endArr = content.find(']', pos);
                if (endArr != std::string::npos) {
                    std::string arr = content.substr(pos + 1, endArr - pos - 1);
                    size_t cur = 0;
                    while (count < kMaxBands && cur < arr.size()) {
                        while (cur < arr.size() && (arr[cur] == ' ' || arr[cur] == '\t' || arr[cur] == '\n' || arr[cur] == '\r')) ++cur;
                        if (cur >= arr.size()) break;
                        size_t next = arr.find(',', cur);
                        std::string token = (next == std::string::npos) ? arr.substr(cur) : arr.substr(cur, next - cur);
                        try {
                            parsed[count++] = std::clamp(std::stof(token), -12.f, 12.f);
                        } catch (...) {}
                        cur = (next == std::string::npos) ? arr.size() : next + 1;
                    }
                }
            }
        }
    }

    if (count > kBands) {
        bandCount_.store(kMaxBands);
        for (int i = 0; i < kMaxBands; ++i) gains_[i].store(i < count ? parsed[i] : 0.f);
    } else if (count > 0) {
        if (bandCount_.load() > kBands) {
            float exp20[kMaxBands];
            expand10To20(parsed, exp20);
            for (int i = 0; i < kMaxBands; ++i) gains_[i].store(exp20[i]);
        } else {
            bandCount_.store(kBands);
            for (int i = 0; i < kBands; ++i) gains_[i].store(i < count ? parsed[i] : 0.f);
        }
    }

    version_.fetch_add(1);
    return count > 0;
}

void Equalizer::updateCoeffs() {
    float maxPos = 0.f;
    const int sr = std::max(8000, sr_.load());
    const int n = bandCount_.load();
    const float* freqs = (n > kBands) ? kDetailFreqs : kFreqs;
    const double qVal = (n > kBands) ? 2.87 : 1.41;

    for (int i = 0; i < kMaxBands; ++i) {
        Biquad& b = bq_[i];
        if (i >= n) {
            b.active = false;
            b.z1[0] = b.z1[1] = 0.f;
            b.z2[0] = b.z2[1] = 0.f;
            continue;
        }
        const float db = gains_[i].load();
        maxPos = std::max(maxPos, db);
        const bool wasActive = b.active;
        b.active = std::fabs(db) > 0.01f;
        if (!b.active) {
            b.z1[0] = b.z1[1] = 0.f;
            b.z2[0] = b.z2[1] = 0.f;
            continue;
        }
        if (!wasActive) {
            b.z1[0] = b.z1[1] = 0.f;
            b.z2[0] = b.z2[1] = 0.f;
        }
        const double A = std::pow(10.0, db / 40.0);
        const double w0 = 2.0 * kPi * std::min<double>(freqs[i], sr * 0.45) / sr;
        const double alpha = std::sin(w0) / (2.0 * qVal);
        const double a0 = 1.0 + alpha / A;
        b.b0 = float((1.0 + alpha * A) / a0);
        b.b1 = float((-2.0 * std::cos(w0)) / a0);
        b.b2 = float((1.0 - alpha * A) / a0);
        b.a1 = b.b1;
        b.a2 = float((1.0 - alpha / A) / a0);
    }
    preamp_ = std::pow(10.f, -(n > kBands ? 0.35f : 0.5f) * maxPos / 20.f);      // hạ nhẹ gain tổng khi boost để tránh clip
}

static inline float softClip(float x) {
    if (!std::isfinite(x)) return 0.f;
    const float t = 0.92f, a = std::fabs(x);
    if (a <= t) return x;
    const float s = t + (1.f - t) * std::tanh((a - t) / (1.f - t));
    return x < 0 ? -s : s;
}

void Equalizer::process(float* s, size_t frames) {
    if (!enabled_.load()) return;
    const uint32_t v = version_.load();
    if (v != applied_) { updateCoeffs(); applied_ = v; }
    const int n = bandCount_.load();
    for (size_t f = 0; f < frames; ++f) {
        for (int ch = 0; ch < 2; ++ch) {
            float x = s[2 * f + ch] * preamp_;
            for (int i = 0; i < n; ++i) {
                Biquad& b = bq_[i];
                if (!b.active) continue;
                float y = b.b0 * x + b.z1[ch];              // Direct Form II transposed
                b.z1[ch] = b.b1 * x - b.a1 * y + b.z2[ch];
                b.z2[ch] = b.b2 * x - b.a2 * y;

                // Bảo vệ chống số NaN / vô cực làm mất tiếng hoàn toàn khi chỉnh EQ
                if (!std::isfinite(y) || !std::isfinite(b.z1[ch]) || !std::isfinite(b.z2[ch])) {
                    b.z1[0] = b.z1[1] = 0.f;
                    b.z2[0] = b.z2[1] = 0.f;
                    y = x;
                }
                x = y;
            }
            s[2 * f + ch] = softClip(x);
        }
    }
}
