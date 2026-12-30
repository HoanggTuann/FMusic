#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "PlayerWidget.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QMediaDevices>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QCloseEvent>
#include <QEventLoop>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QScreen>
#include <QStandardPaths>
#include <QUrl>
#include <thread>
#include <algorithm>
#include <cmath>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSettings>
#include <QWheelEvent>

#include <QShowEvent>
#include <cstring>
#ifdef Q_OS_WIN
#include <windows.h>
#include <objbase.h>
#include <winhttp.h>
#include <dwmapi.h>

namespace {
// GUID_CONSOLE_DISPLAY_STATE: {6fe69556-704a-47a0-8f24-c28d936fda47}
const GUID kGuidConsoleDisplayState = {
    0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 }
};
// GUID_MONITOR_POWER_ON: {02731015-4510-4526-99e6-e5a17ebd1aea}
const GUID kGuidMonitorPowerOn = {
    0x02731015, 0x4510, 0x4526, { 0x99, 0xe6, 0xe5, 0xa1, 0x7e, 0xbd, 0x1a, 0xea }
};

struct FMusicPowerThrottlingState {
    ULONG Version;
    ULONG ControlMask;
    ULONG StateMask;
};

struct FMusicPowerBroadcastSetting {
    GUID  PowerSetting;
    DWORD DataLength;
    UCHAR Data[1];
};

void disableCurrentProcessPowerThrottling() {
    using FnSetProcessInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (!k32) return;
    auto pSetProcInfo = reinterpret_cast<FnSetProcessInfo>(
        reinterpret_cast<void*>(GetProcAddress(k32, "SetProcessInformation")));
    if (!pSetProcInfo) return;

    // Tách làm 2 lệnh vì Windows 10 từ chối cờ 0x4 (chỉ có từ Windows 11 22H2+)
    FMusicPowerThrottlingState eco{ 1, 0x1 /*EXECUTION_SPEED*/, 0 };
    pSetProcInfo(GetCurrentProcess(), 4 /*ProcessPowerThrottling*/, &eco, sizeof(eco));

    FMusicPowerThrottlingState timerRes{ 1, 0x4 /*IGNORE_TIMER_RESOLUTION*/, 0 };
    pSetProcInfo(GetCurrentProcess(), 4 /*ProcessPowerThrottling*/, &timerRes, sizeof(timerRes));
}

void disableCurrentThreadPowerThrottling() {
    using FnSetThreadInfo = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    if (!k32) return;
    auto pSetThreadInfo = reinterpret_cast<FnSetThreadInfo>(
        reinterpret_cast<void*>(GetProcAddress(k32, "SetThreadInformation")));
    if (!pSetThreadInfo) return;

    FMusicPowerThrottlingState eco{ 1, 0x1 /*EXECUTION_SPEED*/, 0 };
    pSetThreadInfo(GetCurrentThread(), 3 /*ThreadPowerThrottling*/, &eco, sizeof(eco));
}

void setHighResTimer(bool enable) {
    using FnTimePeriod = UINT(WINAPI*)(UINT);
    static HMODULE winmm = LoadLibraryW(L"winmm.dll");
    if (!winmm) return;
    static auto pBegin = reinterpret_cast<FnTimePeriod>(
        reinterpret_cast<void*>(GetProcAddress(winmm, "timeBeginPeriod")));
    static auto pEnd = reinterpret_cast<FnTimePeriod>(
        reinterpret_cast<void*>(GetProcAddress(winmm, "timeEndPeriod")));
    if (enable && pBegin) pBegin(1);
    else if (!enable && pEnd) pEnd(1);
}
} // namespace
#endif

#include "AudioDecoder.h"
#include "CoverArt.h"
#include "Equalizer.h"
#include "EqPreset.h"
#include "PlaylistFile.h"

namespace {
constexpr int    kBands = Player::kBands;
constexpr double kPi    = 3.14159265358979323846;
constexpr double kCorner = 0.045;      // bán kính bo góc = 4.5% cạnh ảnh bìa

// ---------- Box blur (trượt cửa sổ O(n)) cho ảnh ARGB32 premultiplied ----------
void boxBlurPass(QImage& img, int r, bool horiz) {
    const int w = img.width(), h = img.height();
    const int len = horiz ? w : h, lines = horiz ? h : w;
    const int stride = int(img.bytesPerLine() / 4);
    const int step = horiz ? 1 : stride, lineStep = horiz ? stride : 1;
    auto* base = reinterpret_cast<uint32_t*>(img.bits());
    std::vector<uint32_t> tmp(static_cast<size_t>(len));
    const int win = 2 * r + 1;
    for (int l = 0; l < lines; ++l) {
        uint32_t* line = base + size_t(l) * lineStep;
        auto px = [&](int i) { return line[size_t(std::clamp(i, 0, len - 1)) * step]; };
        int s0 = 0, s1 = 0, s2 = 0, s3 = 0;
        for (int i = -r; i <= r; ++i) {
            const uint32_t v = px(i);
            s0 += v & 0xFF; s1 += (v >> 8) & 0xFF; s2 += (v >> 16) & 0xFF; s3 += v >> 24;
        }
        for (int i = 0; i < len; ++i) {
            tmp[size_t(i)] = uint32_t(s0 / win) | (uint32_t(s1 / win) << 8) |
                             (uint32_t(s2 / win) << 16) | (uint32_t(s3 / win) << 24);
            const uint32_t a = px(i + r + 1), b = px(i - r);
            s0 += int(a & 0xFF) - int(b & 0xFF);
            s1 += int((a >> 8) & 0xFF) - int((b >> 8) & 0xFF);
            s2 += int((a >> 16) & 0xFF) - int((b >> 16) & 0xFF);
            s3 += int(a >> 24) - int(b >> 24);
        }
        for (int i = 0; i < len; ++i) line[size_t(i) * step] = tmp[size_t(i)];
    }
}

void boxBlur(QImage& img, int r, int passes = 3) {   // 3 lần box ≈ Gaussian
    for (int i = 0; i < passes; ++i) { boxBlurPass(img, r, true); boxBlurPass(img, r, false); }
}

// v1.1 Blur nâng cấp: thu nhỏ 120x120, blur bán kính 12 (3 lượt ≈ Gaussian sâu), tăng bão hoà 1.5, hạ sáng -12% (đồng bộ chuẩn CoreImage của iOS)
QImage makeBackdrop(const QImage& cover) {
    if (cover.isNull()) return QImage();
    QImage s = cover.scaled(120, 120, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
                    .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    s = s.copy((s.width() - 120) / 2, (s.height() - 120) / 2, 120, 120);
    boxBlur(s, 12, 3);
    for (int y = 0; y < s.height(); ++y) {
        for (int x = 0; x < s.width(); ++x) {
            QColor c = s.pixelColor(x, y);
            float h, sat, v, a;
            c.getHsvF(&h, &sat, &v, &a);
            c.setHsvF(h < 0 ? 0 : h, std::min(1.f, sat * 1.50f), std::min(1.f, v * 0.88f), a);
            s.setPixelColor(x, y, c);
        }
    }
    return s;
}

// ---------- Điểm + pháp tuyến ngoài trên chu vi hình chữ nhật bo góc ----------
// s = độ dài cung tính từ giữa cạnh dưới, đi qua phải -> trên -> trái.
struct PerimPt { QPointF p, n; };

PerimPt perimeterPoint(const QRectF& rc, double r, double s) {
    const double hw = rc.width() - 2 * r, hh = rc.height() - 2 * r, q = kPi * r / 2;
    const double lens[9] = { hw / 2, q, hh, q, hw, q, hh, q, hw / 2 };
    int i = 0;
    while (i < 8 && s > lens[i]) { s -= lens[i]; ++i; }
    const double u = lens[i] > 0 ? std::clamp(s / lens[i], 0.0, 1.0) : 0.0;
    auto arc = [&](QPointF c, double deg) {
        const double a = deg * kPi / 180.0;
        const QPointF n(std::cos(a), std::sin(a));
        return PerimPt{ c + n * r, n };
    };
    switch (i) {
    case 0: return { { rc.center().x() + u * hw / 2, rc.bottom() }, { 0, 1 } };
    case 1: return arc({ rc.right() - r, rc.bottom() - r }, 90 - 90 * u);
    case 2: return { { rc.right(), rc.bottom() - r - u * hh }, { 1, 0 } };
    case 3: return arc({ rc.right() - r, rc.top() + r }, -90 * u);
    case 4: return { { rc.right() - r - u * hw, rc.top() }, { 0, -1 } };
    case 5: return arc({ rc.left() + r, rc.top() + r }, -90 - 90 * u);
    case 6: return { { rc.left(), rc.top() + r + u * hh }, { -1, 0 } };
    case 7: return arc({ rc.left() + r, rc.bottom() - r }, 180 - 90 * u);
    default: return { { rc.left() + r + u * hw / 2, rc.bottom() }, { 0, 1 } };
    }
}

QString formatTime(double s) {
    const int t = std::max(0, int(s + 0.5));
    return QString("%1:%2").arg(t / 60).arg(t % 60, 2, 10, QChar('0'));
}
} // namespace

namespace {
constexpr double kRowH = 58.0;
constexpr double kSidebarW = 76.0;
const char* const kFreqLabels[Equalizer::kBands] = {"31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"};

QFont uiFont(int px, bool semibold = false) {
    QFont f(semibold ? "Segoe UI Semibold" : "Segoe UI");
    f.setPixelSize(px);
    return f;
}

QFont uiFontWeight(int px, QFont::Weight w) {
    QFont f(QStringLiteral("Segoe UI"));
    f.setPixelSize(px);
    f.setWeight(w);
    return f;
}

QString fromUtf8(const std::string& s) { return QString::fromUtf8(s.c_str()); }
} // namespace

AudioWorker::~AudioWorker() {
    shutdown();
}

void AudioWorker::applyThreadBoost() {
    if (threadBoosted_) return;
    threadBoosted_ = true;
#ifdef Q_OS_WIN
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (hr == S_OK || hr == S_FALSE) comInit_ = true;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    disableCurrentThreadPowerThrottling();

    using FnAvSetMm = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
    using FnAvSetPrio = BOOL(WINAPI*)(HANDLE, int);
    if (HMODULE avrt = LoadLibraryW(L"avrt.dll")) {
        auto pSetMm = reinterpret_cast<FnAvSetMm>(
            reinterpret_cast<void*>(GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW")));
        auto pSetPrio = reinterpret_cast<FnAvSetPrio>(
            reinterpret_cast<void*>(GetProcAddress(avrt, "AvSetMmThreadPriority")));
        DWORD taskIdx = 0;
        if (pSetMm) avrtHandle_ = pSetMm(L"Pro Audio", &taskIdx);
        if (!avrtHandle_ && pSetMm) {
            taskIdx = 0;
            avrtHandle_ = pSetMm(L"Audio", &taskIdx);
        }
        if (avrtHandle_ && pSetPrio) pSetPrio(avrtHandle_, 2 /*AVRT_PRIORITY_CRITICAL*/);
    }
#endif
}

void AudioWorker::cleanupThreadBoost() {
#ifdef Q_OS_WIN
    if (avrtHandle_) {
        using FnAvRevert = BOOL(WINAPI*)(HANDLE);
        if (HMODULE avrt = GetModuleHandleW(L"avrt.dll")) {
            if (auto pRevert = reinterpret_cast<FnAvRevert>(
                    reinterpret_cast<void*>(GetProcAddress(avrt, "AvRevertMmThreadCharacteristics")))) {
                pRevert(avrtHandle_);
            }
        }
        avrtHandle_ = nullptr;
    }
    if (comInit_) {
        CoUninitialize();
        comInit_ = false;
    }
#endif
    threadBoosted_ = false;
}

void AudioWorker::stopSink() {
    if (sink_) {
        sink_->disconnect(this);
        sink_->stop();
        delete sink_;
        sink_ = nullptr;
    }
    if (pcm_) {
        delete pcm_;
        pcm_ = nullptr;
    }
}

int AudioWorker::initSink(const QAudioDevice& dev, int requestedRate, double volume) {
    if (shuttingDown_) return requestedRate;
    applyThreadBoost();
    stopSink();

    const int safeReq = requestedRate > 0 ? requestedRate : 44100;
    QAudioFormat fmt;
    fmt.setSampleRate(safeReq);
    fmt.setChannelCount(2);
    fmt.setSampleFormat(QAudioFormat::Float);

    QAudioDevice targetDev = dev.isNull() ? QMediaDevices::defaultAudioOutput() : dev;
    if (!targetDev.isFormatSupported(fmt)) {
        qWarning("Thiết bị âm thanh không hỗ trợ float32 %d trực tiếp (Qt sẽ chuyển đổi).", safeReq);
    }

    deviceId_ = targetDev.id();
    volume_ = std::clamp(volume, 0.0, 1.0);
    sink_ = new QAudioSink(targetDev, fmt, this);

    const int actualRate = sink_->format().sampleRate();
    lastRate_ = actualRate > 0 ? actualRate : safeReq;
    sink_->setBufferSize((lastRate_ * 3 / 10) * 2 * int(sizeof(float)));   // ~300 ms chống khựng khi tắt màn hình

    pcm_ = new PcmDevice(p_, this);
    pcm_->open(QIODevice::ReadOnly | QIODevice::Unbuffered);

    connect(sink_, &QAudioSink::stateChanged, this, [this](QAudio::State st) {
        if (shuttingDown_) return;
        if (st == QAudio::StoppedState && sink_ && sink_->error() != QAudio::NoError) {
            QTimer::singleShot(250, this, [this] {
                if (!shuttingDown_ && (!sink_ || sink_->state() == QAudio::StoppedState)) {
                    emit requestReinit();
                }
            });
        }
    });

    sink_->setVolume(float(volume_ * volume_));
    sink_->start(pcm_);
    return lastRate_;
}

void AudioWorker::initSinkAsync(const QAudioDevice& dev, int requestedRate, double volume) {
    const int rate = initSink(dev, requestedRate, volume);
    if (!shuttingDown_ && rate > 0 && rate != requestedRate) {
        emit actualSampleRateChanged(rate);
    }
}

void AudioWorker::ensureRunning(const QAudioDevice& dev, int requestedRate, double volume) {
    if (shuttingDown_) return;
    const bool needReinit = !sink_ || !pcm_
        || sink_->state() == QAudio::StoppedState
        || (!dev.isNull() && dev.id() != deviceId_);
    if (!needReinit) {
        setVolume(volume);
        return;
    }
    const int rate = initSink(dev, requestedRate, volume);
    if (rate > 0 && rate != requestedRate) {
        emit actualSampleRateChanged(rate);
    }
}

void AudioWorker::setVolume(double volume) {
    volume_ = std::clamp(volume, 0.0, 1.0);
    if (sink_) sink_->setVolume(float(volume_ * volume_));
}

void AudioWorker::shutdown() {
    shuttingDown_ = true;
    stopSink();
    cleanupThreadBoost();
}

PlayerWidget::PlayerWidget(QWidget* parent) : QWidget(parent) {
    setAcceptDrops(true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);          // paintEvent luôn phủ kín toàn bộ cửa sổ

#ifdef Q_OS_WIN
    disableCurrentProcessPowerThrottling();
#endif

    title_  = QStringLiteral("Chưa có bài hát");
    artist_ = QStringLiteral("Kéo thả tệp nhạc vào đây hoặc nhấn O");
    setCover(QImage());

    audioThread_ = new QThread(this);
    audioThread_->setObjectName(QStringLiteral("FMusicAudioThread"));
    audioWorker_ = new AudioWorker(player_);
    audioWorker_->moveToThread(audioThread_);
    connect(audioWorker_, &AudioWorker::actualSampleRateChanged, this, [this](int actualRate) {
        if (actualRate > 0 && actualRate != sampleRate_) {
            sampleRate_ = actualRate;
            player_.setSampleRate(actualRate);
        }
    });
    connect(audioWorker_, &AudioWorker::requestReinit, this, [this] {
        scheduleAudioCheck();
    });
    audioThread_->start(QThread::TimeCriticalPriority);

    mediaDevices_ = new QMediaDevices(this);
    connect(mediaDevices_, &QMediaDevices::audioOutputsChanged, this, [this] {
        scheduleAudioCheck();
    });
    audioRecoverTimer_.setSingleShot(true);
    connect(&audioRecoverTimer_, &QTimer::timeout, this, [this] {
        if (!audioWorker_) return;
        const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
        const int sr = sampleRate_;
        const double vol = volume_;
        QMetaObject::invokeMethod(audioWorker_, [w = audioWorker_, dev, sr, vol] {
            w->ensureRunning(dev, sr, vol);
        }, Qt::QueuedConnection);
    });

    loadSettings(false);
    initAudioSink(true);
    loadSettings(true);
    loadEq();
    applyVolume();
    initExtensions();

    connect(&tick_, &QTimer::timeout, this, [this] { onTick(); });
    tick_.start(100);
    frame_.setTimerType(Qt::PreciseTimer);
    connect(&frame_, &QTimer::timeout, this, [this] { update(); });
    clock_.start();
    updateFrameTimer();

    computeLayout();
}

PlayerWidget::~PlayerWidget() {
    tick_.stop();
    frame_.stop();
    audioRecoverTimer_.stop();
    saveSettings();
    saveEq();
    unregisterHotkeys();
    unregisterPowerNotifications();
    setPowerKeepAwake(false);

    if (audioWorker_) audioWorker_->disconnect(this);
    if (audioThread_) {
        if (audioWorker_) {
            QMetaObject::invokeMethod(audioWorker_, [w = audioWorker_] {
                w->shutdown();
            }, Qt::BlockingQueuedConnection);
        }
        audioThread_->quit();
        audioThread_->wait();
        delete audioWorker_;
        audioWorker_ = nullptr;
    }
}

void PlayerWidget::initAudioSink(bool sync) {
    if (!audioWorker_) return;
    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    const int reqRate = sampleRate_;
    const double vol = volume_;
    if (sync) {
        int actualRate = 0;
        QMetaObject::invokeMethod(audioWorker_, [w = audioWorker_, dev, reqRate, vol, &actualRate] {
            actualRate = w->initSink(dev, reqRate, vol);
        }, Qt::BlockingQueuedConnection);
        if (actualRate > 0 && actualRate != sampleRate_) {
            sampleRate_ = actualRate;
            player_.setSampleRate(actualRate);
        }
    } else {
        QMetaObject::invokeMethod(audioWorker_, [w = audioWorker_, dev, reqRate, vol] {
            w->initSinkAsync(dev, reqRate, vol);
        }, Qt::QueuedConnection);
    }
}

void PlayerWidget::scheduleAudioCheck() {
    audioRecoverTimer_.start(300);
}

void PlayerWidget::updateFrameTimer() {
    const bool wantRender = isVisible() && !isMinimized() && !displayOff_;
    if (wantRender) {
        double hz = 60.0;
        if (QScreen* scr = screen()) {
            if (scr->refreshRate() >= 24.0 && scr->refreshRate() <= 360.0) hz = scr->refreshRate();
        }
        const int intervalMs = std::clamp(int(std::round(1000.0 / hz)), 4, 16);
        if (!frame_.isActive() || frame_.interval() != intervalMs) {
            lastMs_ = clock_.elapsed();
            frame_.start(intervalMs);
            update();
        }
    } else {
        if (frame_.isActive()) frame_.stop();
    }
}

void PlayerWidget::setPowerKeepAwake(bool keep) {
#ifdef Q_OS_WIN
    if (keep == powerKeepAwake_) return;
    powerKeepAwake_ = keep;
    setHighResTimer(keep);
    // ES_SYSTEM_REQUIRED giữ CPU/audio chạy bình thường nhưng KHÔNG chặn tắt màn hình
    SetThreadExecutionState(keep ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
#else
    Q_UNUSED(keep);
#endif
}

void PlayerWidget::registerPowerNotifications() {
#ifdef Q_OS_WIN
    using FnRegPower = HDEVNOTIFY(WINAPI*)(HANDLE, LPCGUID, DWORD);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (!u32) return;
    auto pReg = reinterpret_cast<FnRegPower>(
        reinterpret_cast<void*>(GetProcAddress(u32, "RegisterPowerSettingNotification")));
    if (!pReg) return;
    const HWND hwnd = reinterpret_cast<HWND>(winId());
    if (!displayNotify_) displayNotify_ = pReg(hwnd, &kGuidConsoleDisplayState, 0 /*DEVICE_NOTIFY_WINDOW_HANDLE*/);
    if (!monitorNotify_) monitorNotify_ = pReg(hwnd, &kGuidMonitorPowerOn, 0 /*DEVICE_NOTIFY_WINDOW_HANDLE*/);
#endif
}

void PlayerWidget::unregisterPowerNotifications() {
#ifdef Q_OS_WIN
    using FnUnregPower = BOOL(WINAPI*)(HANDLE);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (!u32) return;
    auto pUnreg = reinterpret_cast<FnUnregPower>(
        reinterpret_cast<void*>(GetProcAddress(u32, "UnregisterPowerSettingNotification")));
    if (!pUnreg) return;
    if (displayNotify_) { pUnreg(displayNotify_); displayNotify_ = nullptr; }
    if (monitorNotify_) { pUnreg(monitorNotify_); monitorNotify_ = nullptr; }
#endif
}

// ------------------------------- danh sách phát -------------------------------

void PlayerWidget::addTracks(const QStringList& files) {
    for (const QString& f : files) {
        Track t;
        t.path = f;
        t.title = QFileInfo(f).completeBaseName();      // tạm dùng tên tệp, metadata thật được đọc nền ở onTick()
        playlist_.push_back(t);
    }
}

void PlayerWidget::openFiles(const QStringList& files) {
    if (files.isEmpty()) return;
    playlist_.clear();
    probeCursor_ = 0;
    queueScroll_ = 0;
    addTracks(files);
    loadIndex(0, true);
    saveSettings();
}

void PlayerWidget::addFiles(const QStringList& files) {
    if (files.isEmpty()) return;
    const bool wasEmpty = playlist_.isEmpty();
    addTracks(files);
    if (wasEmpty) loadIndex(0, true);
    saveSettings();
}

void PlayerWidget::removeTrack(int i) {
    if (i < 0 || i >= playlist_.size()) return;
    if (playlist_.size() == 1) { clearPlaylist(); return; }
    const bool wasPlaying = player_.playing();
    playlist_.remove(i);
    if (i < probeCursor_) --probeCursor_;
    if (i < index_) { --index_; }
    else if (i == index_) {
        index_ = std::min(index_, int(playlist_.size()) - 1);
        loadIndex(index_, wasPlaying);
    }
    saveSettings();
}

void PlayerWidget::clearPlaylist() {
    player_.pause();
    setPowerKeepAwake(false);
    playlist_.clear();
    index_ = -1;
    probeCursor_ = 0;
    queueScroll_ = 0;
    lyrics_.clear();
    lyricLayoutW_ = -1;
    title_  = QStringLiteral("Chưa có bài hát");
    artist_ = QStringLiteral("Kéo thả tệp nhạc vào đây hoặc nhấn O");
    setWindowTitle(QStringLiteral("FMusic"));
    setCover(QImage());
    saveSettings();
}

void PlayerWidget::loadIndex(int i, bool autoplay) {
    if (i < 0 || i >= playlist_.size()) return;
    index_ = i;
    Track& tr = playlist_[i];
    std::string err;
    if (!player_.load(tr.path.toUtf8().toStdString(), &err)) {
        title_ = QStringLiteral("Không thể mở tệp");
        artist_ = fromUtf8(err);
        lyrics_.clear();
        lyricLayoutW_ = -1;
        player_.pause();
        setPowerKeepAwake(false);
        return;
    }
    const TrackInfo& ti = player_.info();
    title_  = fromUtf8(ti.title);
    artist_ = fromUtf8(ti.artist);
    {
        QStringList fmtParts;
        if (!ti.codecName.empty()) fmtParts << fromUtf8(ti.codecName);
        if (ti.bitsPerSample > 0) fmtParts << QString("%1-bit").arg(ti.bitsPerSample);
        if (ti.sampleRate > 0) {
            const double khz = ti.sampleRate / 1000.0;
            fmtParts << QString("%1 kHz").arg(std::abs(khz - std::round(khz)) < 0.05
                                              ? QString::number(int(std::round(khz)))
                                              : QString::number(khz, 'f', 1));
        }
        formatBadge_ = fmtParts.join(QStringLiteral(" · "));
    }
    tr.title = title_; tr.artist = artist_; tr.duration = ti.duration; tr.probed = true;
    setWindowTitle(artist_.isEmpty() ? title_ : title_ + " — " + artist_);

    QImage img;
    const auto& raw = player_.coverArt();
    if (!raw.empty()) {
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (decodeCoverArt(ti.coverCodecId, raw.data(), raw.size(), 1024, rgba, w, h))   // libavcodec + libswscale
            img = QImage(rgba.data(), w, h, w * 4, QImage::Format_RGBA8888).copy();
        if (img.isNull()) img.loadFromData(raw.data(), uint(raw.size()));                // fallback: Qt tự giải mã
    }
    setCover(img);
    loadLyrics(tr.path, ti);

    // cuộn danh sách tới bài đang phát
    queueScroll_ = std::max(0.0, i * kRowH - 3 * kRowH);

    if (autoplay) player_.play();
    setPowerKeepAwake(player_.playing());
}

void PlayerWidget::loadLyrics(const QString& path, const TrackInfo& ti) {
    std::string text;
    const QFileInfo fi(path);
    QFile f(fi.dir().filePath(fi.completeBaseName() + QStringLiteral(".lrc")));      // ưu tiên .lrc cạnh tệp nhạc
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray b = f.readAll();
        text.assign(b.constData(), size_t(b.size()));
    }
    if (text.empty()) text = ti.lyrics;                                               // rồi tới lời nhúng trong tag
    lyrics_.parse(text);
    lyricLayoutW_ = -1;
    lyricSnap_ = true;
    lyricManual_ = 0.0;
    lyricScroll_ = 0.0;
}

void PlayerWidget::setCover(const QImage& src) {
    QImage img = src;
    if (img.isNull()) {                           // ảnh bìa mặc định
        img = QImage(512, 512, QImage::Format_ARGB32_Premultiplied);
        QPainter q(&img);
        q.setRenderHint(QPainter::Antialiasing);
        QLinearGradient g(0, 0, 512, 512);
        g.setColorAt(0, QColor(70, 70, 96));
        g.setColorAt(1, QColor(22, 22, 32));
        q.fillRect(img.rect(), g);
        q.setPen(QColor(255, 255, 255, 110));
        QFont f("Segoe UI Symbol"); f.setPixelSize(260); q.setFont(f);
        q.drawText(img.rect(), Qt::AlignCenter, QStringLiteral("♪"));
    }
    // Cắt vuông giữa + bo góc anti-alias một lần
    const int minSide = std::min(img.width(), img.height());
    const int side = std::min(minSide, 900);
    const QImage sq = img.copy((img.width() - minSide) / 2, (img.height() - minSide) / 2, minSide, minSide)
                          .scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage rounded(side, side, QImage::Format_ARGB32_Premultiplied);
    rounded.fill(Qt::transparent);
    {
        QPainter q(&rounded);
        q.setRenderHint(QPainter::Antialiasing);
        q.setPen(Qt::NoPen);
        q.setBrush(QBrush(sq));
        q.drawRoundedRect(QRectF(0, 0, side, side), side * kCorner, side * kCorner);
    }
    cover_ = QPixmap::fromImage(rounded);

    bgPrev_ = bg_;
    bg_ = QPixmap::fromImage(makeBackdrop(img));
    bgFade_ = bgPrev_.isNull() ? 1.f : 0.f;

    if (src.isNull()) {
        coverAccent_ = QColor();
    } else {
        const QImage small = img.scaled(24, 24, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                .convertToFormat(QImage::Format_ARGB32);
        double bestScore = -1.0;
        QColor best;
        for (int y = 0; y < 24; ++y) {
            for (int x = 0; x < 24; ++x) {
                const QColor c = small.pixelColor(x, y);
                const double r = c.redF(), g = c.greenF(), b = c.blueF();
                const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
                const double sat = mx > 0 ? (mx - mn) / mx : 0.0;
                const double lum = 0.299 * r + 0.587 * g + 0.114 * b;
                if (lum < 0.15 || lum > 0.88) continue;
                const double score = sat * 2.2 + (1.0 - std::abs(lum - 0.52));
                if (score > bestScore) {
                    bestScore = score;
                    best = QColor(c.red(), c.green(), c.blue());
                }
            }
        }
        coverAccent_ = best;
    }
}

void PlayerWidget::rebuildShuffleOrder(int anchor) {
    shuffleOrder_.clear();
    shuffleCursor_ = 0;
    const int n = playlist_.size();
    if (n <= 0) return;
    QVector<int> rest;
    rest.reserve(n);
    for (int i = 0; i < n; ++i) {
        if (i != anchor) rest.append(i);
    }
    for (int i = rest.size() - 1; i > 0; --i) {
        const int j = int(QRandomGenerator::global()->bounded(i + 1));
        rest.swapItemsAt(i, j);
    }
    if (anchor >= 0 && anchor < n) shuffleOrder_.append(anchor);
    shuffleOrder_.append(rest);
}

void PlayerWidget::next(bool automatic) {
    if (playlist_.isEmpty()) return;
    if (automatic && repeat_ == 2) { player_.seek(0); player_.play(); return; }       // lặp 1 bài
    const int n = playlist_.size();
    int target = -1;
    if (shuffle_) {
        if (n == 1) {
            if (!automatic || repeat_ == 1) target = 0;
        } else {
            if (shuffleOrder_.size() != n) rebuildShuffleOrder(index_);
            if (shuffleCursor_ + 1 < shuffleOrder_.size()) {
                shuffleCursor_ += 1;
                target = shuffleOrder_[shuffleCursor_];
            } else if (!automatic || repeat_ == 1) {
                const int prevIdx = index_;
                rebuildShuffleOrder(-1);
                if (shuffleOrder_.size() > 1 && shuffleOrder_[0] == prevIdx) {
                    shuffleOrder_.swapItemsAt(0, 1);
                }
                shuffleCursor_ = 0;
                target = shuffleOrder_[0];
            }
        }
    } else if (index_ + 1 < n) {
        target = index_ + 1;
    } else if (repeat_ == 1) {
        target = 0;
    }
    if (target >= 0) loadIndex(target, true);
    else { player_.pause(); player_.seek(0); setPowerKeepAwake(false); }                                       // hết danh sách
}

void PlayerWidget::prev() {
    if (player_.position() > 3.0) {
        player_.seek(0);
    } else if (shuffle_ && shuffleCursor_ > 0 && shuffleCursor_ - 1 < shuffleOrder_.size()) {
        shuffleCursor_ -= 1;
        loadIndex(shuffleOrder_[shuffleCursor_], true);
    } else if (index_ > 0) {
        loadIndex(index_ - 1, true);
    } else {
        player_.seek(0);
    }
}

void PlayerWidget::togglePlay() {
    if (playlist_.isEmpty()) { openDialog(false); return; }
    if (player_.playing()) { player_.pause(); setPowerKeepAwake(false); updateMedia(); return; }
    if (player_.ended()) player_.seek(0);
    player_.play();
    setPowerKeepAwake(player_.playing());
    updateMedia();
}

void PlayerWidget::openDialog(bool append) {
    const QString filter = QStringLiteral(
        "Tất cả được hỗ trợ (*.mp3 *.flac *.m4a *.aac *.wav *.ogg *.opus *.wma *.ape *.aiff *.wv *.fpl);;"
        "Danh sách phát FMusic (*.fpl);;"
        "Tệp âm thanh (*.mp3 *.flac *.m4a *.aac *.wav *.ogg *.opus *.wma *.ape *.aiff *.wv);;"
        "Mọi tệp (*)");
    const QStringList files = QFileDialog::getOpenFileNames(this, QStringLiteral("Mở nhạc hoặc danh sách phát"), QString(), filter);
    if (files.isEmpty()) return;

    if (files.size() == 1 && files.first().endsWith(QStringLiteral(".fpl"), Qt::CaseInsensitive)) {
        loadPlaylist(files.first());
        return;
    }
    if (append) addFiles(files); else openFiles(files);
}

// v1.1 Streaming qua localhost / HTTP / HTTPS / Cloud direct links
void PlayerWidget::openUrlDialog() {
    bool ok = false;
    const QString url = QInputDialog::getText(
        this, QStringLiteral("Phát trực tuyến (Streaming)"),
        QStringLiteral("Nhập URL stream (HTTP, HTTPS, Localhost, Google Drive direct link...):"),
        QLineEdit::Normal, QStringLiteral("http://localhost:8080/"), &ok);
    if (ok && !url.trimmed().isEmpty()) {
        Track t;
        t.path = url.trimmed();
        t.title = t.path;
        playlist_.push_back(t);
        loadIndex(playlist_.size() - 1, true);
    }
}

// v1.1 Lưu danh sách phát thành file .fpl (chỉ lưu đường dẫn, không sao chép nhạc)
void PlayerWidget::savePlaylist() {
    if (playlist_.isEmpty()) return;
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Lưu danh sách phát"), QString(),
        QStringLiteral("Danh sách phát FMusic (*.fpl)"));
    if (path.isEmpty()) return;

    std::vector<std::string> paths;
    paths.reserve(playlist_.size());
    for (const Track& t : playlist_) paths.push_back(t.path.toUtf8().toStdString());
    if (PlaylistFile::save(path.toUtf8().toStdString(), paths)) {
        lastPlaylistPath_ = path;
    }
}

void PlayerWidget::loadPlaylist(const QString& path) {
    std::vector<std::string> paths;
    if (PlaylistFile::load(path.toUtf8().toStdString(), paths)) {
        QStringList list;
        for (const auto& p : paths) list.append(QString::fromUtf8(p.c_str()));
        openFiles(list);
        lastPlaylistPath_ = path;
    }
}

// v1.1 Lưu / Tải EQ Preset định dạng FEQ (JSON)
void PlayerWidget::saveEqPreset() {
    const QString path = QFileDialog::getSaveFileName(
        this, QStringLiteral("Xuất Preset Equalizer"), QStringLiteral("Preset.feq"),
        QStringLiteral("Preset FMusic EQ (*.feq)"));
    if (path.isEmpty()) return;

    const QString baseName = QFileInfo(path).completeBaseName();
    player_.eq().savePreset(path.toUtf8().toStdString(), baseName.toUtf8().toStdString());
}

void PlayerWidget::loadEqPreset(const QString& path) {
    QString p = path;
    if (p.isEmpty()) {
        p = QFileDialog::getOpenFileName(
            this, QStringLiteral("Nhập Preset Equalizer"), QString(),
            QStringLiteral("Preset FMusic EQ (*.feq);;Tất cả (*)"));
    }
    if (p.isEmpty()) return;
    if (player_.eq().loadPreset(p.toUtf8().toStdString())) {
        eqPreset_ = -1;     // chế độ preset tuỳ chỉnh
        player_.eq().setEnabled(true);
        saveEq();
    }
}

void PlayerWidget::onTick() {
    // Probe metadata ngầm (tạm dừng khi màn hình tắt để tránh I/O đĩa không cần thiết)
    if (!displayOff_ && probeCursor_ < playlist_.size()) {
        Track& t = playlist_[probeCursor_++];
        if (!t.probed) {
            TrackInfo info;
            if (AudioDecoder::probe(t.path.toUtf8().toStdString(), info)) {
                if (!info.title.empty()) t.title = fromUtf8(info.title);
                t.artist = fromUtf8(info.artist);
                t.duration = info.duration;
            }
            t.probed = true;
        }
    }
    if (player_.playing() && player_.ended()) next(true);
    setPowerKeepAwake(player_.playing());
    updateMedia();
    if (panelAnim_ > 0.005f && shownPanel_ == Panel::Analyzer && player_.playing()) {
        const float maxF = (analyzerMaxFreq_ > 20000.f && sampleRate_ >= 96000) ? 48000.f : 20000.f;
        QVector<float> slice(48);
        player_.spectrogramSlice(slice.data(), slice.size(), maxF);
        spectroHistory_.append(slice);
        if (spectroHistory_.size() > 72) spectroHistory_.removeFirst();
        update();
    }
}

void PlayerWidget::updateDrag(double x) {
    if (player_.duration() <= 0) return;
    const double f = std::clamp((x - progRect_.left()) / progRect_.width(), 0.0, 1.0);
    dragPos_ = f * player_.duration();
}

void PlayerWidget::togglePanel(Panel p) {
    if (panel_ == p) panel_ = Panel::None;
    else { panel_ = p; shownPanel_ = p; }
}

void PlayerWidget::handlePanelPress(const QPointF& pt, Qt::MouseButton b) {
    switch (shownPanel_) {
    case Panel::Lyrics: {
        if (b != Qt::LeftButton) break;
        if (lyricTranslitRect_.contains(pt)) {
            setShowTranslit_ = !setShowTranslit_;
            lyricLayoutW_ = -1;
            saveSettings();
            break;
        }
        const auto& lines = lyrics_.lines();
        for (int i = 0; i < lyricH_.size() && i < int(lines.size()); ++i) {
            const QRectF r(panelInner().left(), listTop() + lyricY_[i] - lyricScroll_, panelInner().width(), lyricH_[i]);
            if (r.contains(pt) && lines[i].time >= 0) {
                player_.seek(std::max(0.0, lines[i].time - setLyricOffsetMs_ / 1000.0));
                lyricSnap_ = true;
                break;
            }
        }
        break;
    }
    case Panel::Queue: {
        if (b == Qt::LeftButton) {
            if (queueClearRect().contains(pt)) { clearPlaylist(); break; }
            if (queueAddRect().contains(pt))   { openDialog(true); break; }
            if (queueSearchRect().contains(pt)) {
                bool ok = false;
                const QString q = QInputDialog::getText(
                    this, QStringLiteral("Tìm bài hát trong danh sách"),
                    QStringLiteral("Nhập tên bài hát hoặc nghệ sĩ (để trống để hiện tất cả):"),
                    QLineEdit::Normal, queueFilter_, &ok);
                if (ok) {
                    queueFilter_ = q.trimmed();
                    queueScroll_ = 0.0;
                }
                break;
            }
            const int r = rowAt(pt);
            if (r >= 0) loadIndex(r, true);
        } else if (b == Qt::RightButton) {
            const int r = rowAt(pt);
            if (r >= 0) removeTrack(r);
        }
        break;
    }
    case Panel::Eq: {
        if (b != Qt::LeftButton) break;
        if (eqToggleRect().contains(pt)) {
            player_.eq().setEnabled(!player_.eq().enabled());
            saveEq();
            break;
        }
        for (int i = 0; i < 3; ++i) {
            if (srRects_[i].contains(pt)) {
                const int rates[3] = { 44100, 48000, 96000 };
                if (sampleRate_ != rates[i]) {
                    sampleRate_ = rates[i];
                    player_.setSampleRate(sampleRate_);
                    initAudioSink(true);
                    saveSettings();
                }
                return;
            }
        }
        if (eqModeRects_[0].contains(pt) && eqBandCount_ != 10) {
            eqBandCount_ = 10;
            player_.eq().setBandCount(10);
            saveEq();
            break;
        }
        if (eqModeRects_[1].contains(pt) && eqBandCount_ != 20) {
            eqBandCount_ = 20;
            player_.eq().setBandCount(20);
            saveEq();
            break;
        }
        if (eqSaveRect_.contains(pt)) {
            saveEqPreset();
            break;
        }
        if (eqExportRect_.contains(pt)) {
            loadEqPreset(QString());
            break;
        }
        for (int i = 0; i < Equalizer::kPresetCount; ++i) {
            if (presetRect(i).contains(pt)) {
                eqPreset_ = i;
                player_.eq().applyPreset(i);
                player_.eq().setEnabled(true);
                saveEq();
                break;
            }
        }
        const EqGeom g = eqGeom();
        for (int k = 0; k < eqBandCount_; ++k) {
            if (QRectF(g.left + k * g.colW, g.top - 12, g.colW, g.h + 24).contains(pt)) {
                eqDrag_ = k;
                setEqFromY(k, pt.y());
                break;
            }
        }
        break;
    }
    case Panel::Extensions: {
        if (b != Qt::LeftButton) break;
        if (extYtChipRect_.contains(pt)) { ytDirectEnabled_ = !ytDirectEnabled_; saveSettings(); update(); break; }
        if (extExtChipRect_.contains(pt)) { extSearchEnabled_ = !extSearchEnabled_; saveSettings(); update(); break; }
        if (extAddRect_.contains(pt)) {
            QMenu menu(this);
            QAction* aFile = menu.addAction(QStringLiteral("Chọn tệp .spotiflac-ext / .sflx"));
            QAction* aRepo = menu.addAction(QStringLiteral("Import từ GitHub Repo"));
            QAction* chosen = menu.exec(QCursor::pos());
            if (chosen == aFile) importExtArchive();
            else if (chosen == aRepo) importExtFromGitHub();
            break;
        }
        if (extSearchBoxRect_.contains(pt)) {
            bool ok = false;
            const QString q = QInputDialog::getText(this, QStringLiteral("Tìm nhạc qua Extension"),
                                                    QStringLiteral("Nhập tên bài hát / nghệ sĩ:"),
                                                    QLineEdit::Normal, extSearchQuery_, &ok);
            if (ok && !q.trimmed().isEmpty()) {
                extSearchQuery_ = q.trimmed();
                searchWithExtensions();
            }
            break;
        }
        const QRectF in = panelInner();
        double curY = in.top() + 136.0 - extScroll_;
        for (size_t i = 0; i < extensions_.size(); ++i) {
            const QRectF row(in.left(), curY, in.width(), 50.0);
            const QRectF swR(row.right() - 86, row.center().y() - 13, 44, 26);
            const QRectF delR(row.right() - 34, row.center().y() - 13, 30, 26);
            if (swR.contains(pt)) {
                extHost_.setEnabled(extensions_[i].id, !extensions_[i].enabled);
                refreshExtensions();
                return;
            }
            if (delR.contains(pt)) {
                extHost_.removeExtension(extensions_[i].id);
                refreshExtensions();
                return;
            }
            curY += 56.0;
        }
        if (!extSearchResults_.empty()) {
            curY += 32.0;
            for (size_t i = 0; i < extSearchResults_.size(); ++i) {
                const QRectF row(in.left(), curY, in.width(), 52.0);
                if (row.contains(pt)) {
                    playExtTrack(int(i));
                    return;
                }
                curY += 56.0;
            }
        }
        break;
    }
    case Panel::Settings: {
        if (b != Qt::LeftButton) break;
        for (int p = 0; p < 10; ++p) {
            if (paletteRects_[p].contains(pt)) {
                accentPalette_ = p;
                saveSettings();
                update();
                return;
            }
        }
        for (int i = 0; i < 10; ++i) {
            const QRectF r = settingsRow(i);
            if (!r.contains(pt)) continue;
            if (i == 0) { lightMode_ = !lightMode_; applyWindowTheme(); saveSettings(); }
            else if (i == 1) { /* palette handled above */ }
            else if (i == 2) { resumeOnLaunch_ = !resumeOnLaunch_; saveSettings(); }
            else if (i == 3) { ytDirectEnabled_ = !ytDirectEnabled_; saveSettings(); }
            else if (i == 4) { extSearchEnabled_ = !extSearchEnabled_; saveSettings(); }
            else if (i == 5) {
                QDesktopServices::openUrl(QUrl(QStringLiteral("https://music.youtube.com")));
                bool ok = false;
                const QString cur = fromUtf8(extHost_.youtubeCookie());
                const QString ck = QInputDialog::getText(
                    this, QStringLiteral("Xác thực YouTube Music (Không phải bot)"),
                    QStringLiteral("Đăng nhập/xác thực trên trình duyệt vừa mở, sau đó dán Cookie (hoặc để trống để xoá):"),
                    QLineEdit::Normal, cur, &ok);
                if (ok) extHost_.setYouTubeCookie(ck.trimmed().toUtf8().toStdString());
            }
            else if (i == 6) { setAmbient_ = !setAmbient_; saveSettings(); }
            else if (i == 7) { setShowCover_ = !setShowCover_; saveSettings(); }
            else if (i == 8 || i == 9) { setDrag_ = i; setSettingFromX(i, pt.x()); }
            break;
        }
        break;
    }
    case Panel::Analyzer: {
        if (b != Qt::LeftButton) break;
        for (int m = 0; m < 3; ++m) {
            if (analyzerTabRects_[m].contains(pt)) { analyzerMode_ = m; update(); return; }
        }
        if (analyzerBandRect_.contains(pt)) { analyzerBandCount_ = (analyzerBandCount_ == 20 ? 10 : 20); update(); return; }
        if (analyzerFreqRect_.contains(pt)) { analyzerMaxFreq_ = (analyzerMaxFreq_ > 20000.f ? 20000.f : 48000.f); update(); return; }
        break;
    }
    default: break;
    }
}

void PlayerWidget::mousePressEvent(QMouseEvent* e) {
    if (displayOff_) { displayOff_ = false; updateFrameTimer(); }
    const QPointF pt = e->position();
    if (fmusicBtnRect_.contains(pt) && e->button() == Qt::LeftButton) {
        dockCollapsed_ = !dockCollapsed_;
        update();
        return;
    }
    if (analyzerBtnRect_.contains(pt) && e->button() == Qt::LeftButton) {
        togglePanel(Panel::Analyzer);
        return;
    }
    // v1.3: Thứ tự nav: 0=Đang phát, 1=Lời, 2=Danh sách, 3=EQ, 4=Tiện ích, 5=Cài đặt
    static const Panel navPanels[6] = {
        Panel::None, Panel::Lyrics, Panel::Queue, Panel::Eq, Panel::Extensions, Panel::Settings
    };
    if (!dockCollapsed_) {
        for (int k = 0; k < 6; ++k) {
            if (navRects_[k].contains(pt)) {
                if (e->button() == Qt::LeftButton) {
                    if (k == 0) panel_ = Panel::None;
                    else togglePanel(navPanels[k]);
                }
                return;
            }
        }
    }
    if (panelAnim_ > 0.5f && panelRect_.contains(pt)) { handlePanelPress(pt, e->button()); return; }
    if (e->button() != Qt::LeftButton) return;
    if (prevRect_.contains(pt)) { prev(); return; }
    if (nextRect_.contains(pt)) { next(false); return; }
    if (playRect_.contains(pt)) { togglePlay(); return; }
    if (shufRect_.contains(pt)) { shuffle_ = !shuffle_; if (shuffle_) rebuildShuffleOrder(index_); saveSettings(); return; }
    if (repRect_.contains(pt))  { repeat_ = (repeat_ + 1) % 3; saveSettings(); return; }
    if (progRect_.adjusted(-8, -14, 8, 14).contains(pt) && player_.duration() > 0) {
        dragging_ = true;
        updateDrag(pt.x());
    }
}

void PlayerWidget::mouseDoubleClickEvent(QMouseEvent* e) {
    if (panel_ == Panel::Eq && panelAnim_ > 0.5f && e->button() == Qt::LeftButton) {
        const EqGeom g = eqGeom();
        for (int k = 0; k < eqBandCount_; ++k) {
            if (QRectF(g.left + k * g.colW, g.top - 12, g.colW, g.h + 24).contains(e->position())) {
                player_.eq().setGain(k, 0.f);                 // nhấp đúp = đưa băng về 0 dB
                eqPreset_ = -1;
                saveEq();
                return;
            }
        }
    }
}

void PlayerWidget::mouseMoveEvent(QMouseEvent* e) {
    const QPointF pt = e->position();
    if (dragging_) { updateDrag(pt.x()); return; }
    if (eqDrag_ >= 0) { setEqFromY(eqDrag_, pt.y()); return; }
    if (setDrag_ >= 0) { setSettingFromX(setDrag_, pt.x()); return; }

    hoverProg_ = progRect_.adjusted(-8, -14, 8, 14).contains(pt);
    hoverRow_ = (panel_ == Panel::Queue && panelAnim_ > 0.5f) ? rowAt(pt) : -1;
    bool hand = hoverProg_ || hoverRow_ >= 0 || prevRect_.contains(pt) ||
                nextRect_.contains(pt) || playRect_.contains(pt) || shufRect_.contains(pt) || repRect_.contains(pt);
    for (const QRectF& r : navRects_) hand = hand || r.contains(pt);
    setCursor(hand ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void PlayerWidget::mouseReleaseEvent(QMouseEvent* e) {
    if (dragging_ && e->button() == Qt::LeftButton) {
        dragging_ = false;
        player_.seek(dragPos_);
    }
    eqDrag_ = -1;
    setDrag_ = -1;
}

void PlayerWidget::wheelEvent(QWheelEvent* e) {
    const double d = e->angleDelta().y();
    if (panel_ == Panel::Lyrics && panelAnim_ > 0.5f) {
        lyricScroll_ = std::clamp(lyricScroll_ - d * 0.7, 0.0, std::max(0.0, lyricTotalH_ - panelInner().height() + 100));
        lyricSnap_ = false;
        lyricManual_ = 3.0; // tạm dừng snap trong 3 giây
    } else if (panel_ == Panel::Queue && panelAnim_ > 0.5f) {
        queueScroll_ = std::clamp(queueScroll_ - d * 0.7, 0.0, std::max(0.0, playlist_.size() * kRowH - panelInner().height() + 80));
    } else if (panel_ == Panel::Extensions && panelAnim_ > 0.5f) {
        const double totalH = extensions_.size() * 56.0 + (extSearchResults_.empty() ? 0.0 : (36.0 + extSearchResults_.size() * 56.0));
        extScroll_ = std::clamp(extScroll_ - d * 0.7, 0.0, std::max(0.0, totalH - panelInner().height() + 180));
    } else {
        volume_ = std::clamp(volume_ + (d > 0 ? 0.04 : -0.04), 0.0, 1.0);
        applyVolume();
        saveSettings();
    }
}

void PlayerWidget::keyPressEvent(QKeyEvent* e) {
    if (displayOff_) { displayOff_ = false; updateFrameTimer(); }
    if (e->modifiers() & Qt::ControlModifier) {
        if (e->key() == Qt::Key_S) { savePlaylist(); return; }
        if (e->key() == Qt::Key_O) { openDialog(false); return; }
        if (e->key() == Qt::Key_U) { openUrlDialog(); return; }
    }
    switch (e->key()) {
    case Qt::Key_Space: togglePlay(); break;
    case Qt::Key_Right: player_.seek(player_.position() + 5); break;
    case Qt::Key_Left:  player_.seek(player_.position() - 5); break;
    case Qt::Key_N:     next(false); break;
    case Qt::Key_P:     prev(); break;
    case Qt::Key_O:     openDialog(false); break;
    case Qt::Key_U:     openUrlDialog(); break;
    case Qt::Key_L:     togglePanel(Panel::Lyrics); break;
    case Qt::Key_Q:     togglePanel(Panel::Queue); break;
    case Qt::Key_E:     togglePanel(Panel::Eq); break;
    case Qt::Key_S:     shuffle_ = !shuffle_; saveSettings(); break;
    case Qt::Key_R:     repeat_ = (repeat_ + 1) % 3; saveSettings(); break;
    case Qt::Key_Escape: panel_ = Panel::None; break;
    case Qt::Key_Comma: togglePanel(Panel::Settings); break;
    case Qt::Key_Up:    volume_ = std::min(1.0, volume_ + 0.05); applyVolume(); saveSettings(); break;
    case Qt::Key_Down:  volume_ = std::max(0.0, volume_ - 0.05); applyVolume(); saveSettings(); break;
    default: QWidget::keyPressEvent(e);
    }
}

void PlayerWidget::dragEnterEvent(QDragEnterEvent* e) {
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void PlayerWidget::dropEvent(QDropEvent* e) {
    QStringList files;
    for (const QUrl& u : e->mimeData()->urls()) {
        if (u.isLocalFile()) {
            const QString f = u.toLocalFile();
            if (f.endsWith(QStringLiteral(".fpl"), Qt::CaseInsensitive)) {
                loadPlaylist(f);
                return;
            }
            if (f.endsWith(QStringLiteral(".feq"), Qt::CaseInsensitive)) {
                loadEqPreset(f);
                return;
            }
            if (f.endsWith(QStringLiteral(".spotiflac-ext"), Qt::CaseInsensitive)) {
                auto r = extHost_.importArchiveFile(f.toUtf8().toStdString());
                extStatus_ = r.ok ? QStringLiteral("Đã cài extension!") : fromUtf8(r.error);
                refreshExtensions();
                panel_ = Panel::Extensions;
                shownPanel_ = Panel::Extensions;
                return;
            }
            files << f;
        }
    }
    openFiles(files);
}

// ------------------------------- layout -------------------------------

QRectF PlayerWidget::panelInner() const { return panelRect_.adjusted(20, 18, -20, -18); }
double PlayerWidget::listTop() const { return panelInner().top() + 58.0; }

QVector<int> PlayerWidget::filteredQueueIndices() const {
    QVector<int> out;
    out.reserve(playlist_.size());
    if (queueFilter_.isEmpty()) {
        for (int i = 0; i < playlist_.size(); ++i) out.append(i);
        return out;
    }
    const QString needle = queueFilter_;
    for (int i = 0; i < playlist_.size(); ++i) {
        const Track& t = playlist_[i];
        if (t.title.contains(needle, Qt::CaseInsensitive) ||
            t.artist.contains(needle, Qt::CaseInsensitive) ||
            t.path.contains(needle, Qt::CaseInsensitive)) {
            out.append(i);
        }
    }
    return out;
}

int PlayerWidget::rowAt(const QPointF& pt) const {
    const QRectF in = panelInner();
    if (pt.x() < in.left() - 6 || pt.x() > in.right() + 6 || pt.y() < listTop() || pt.y() > in.bottom()) return -1;
    const QVector<int> vis = filteredQueueIndices();
    const int r = int((pt.y() - listTop() + queueScroll_) / kRowH);
    return (r >= 0 && r < vis.size()) ? vis[r] : -1;
}

QRectF PlayerWidget::queueAddRect() const {
    const QRectF in = panelInner();
    return QRectF(in.right() - 68, in.top() + 8, 68, 30);
}

QRectF PlayerWidget::queueClearRect() const {
    const QRectF in = panelInner();
    return QRectF(in.right() - 148, in.top() + 8, 74, 30);
}

QRectF PlayerWidget::queueSearchRect() const {
    const QRectF in = panelInner();
    return QRectF(in.right() - 216, in.top() + 8, 62, 30);
}

QRectF PlayerWidget::presetRect(int i) const {
    const QRectF in = panelInner();
    const double w = (in.width() - 8 * 4) / 5.0;
    const int row = i / 5, col = i % 5;
    return QRectF(in.left() + col * (w + 8), in.top() + 46 + row * 34, w, 28);
}

QRectF PlayerWidget::eqToggleRect() const {
    const QRectF in = panelInner();
    return QRectF(in.right() - 48, in.top() + 4, 48, 28);
}

PlayerWidget::EqGeom PlayerWidget::eqGeom() const {
    const QRectF in = panelInner();
    const double top = in.top() + 216.0;
    const double h = std::max(105.0, in.bottom() - top - 70.0);
    const double colW = in.width() / std::max(1, eqBandCount_);
    return EqGeom{ in.left(), top, h, colW };
}

void PlayerWidget::setEqFromY(int band, double y) {
    const EqGeom g = eqGeom();
    const double f = std::clamp((y - g.top) / g.h, 0.0, 1.0);
    const float db = float((1.0 - f) * 24.0 - 12.0);
    player_.eq().setGain(band, db);
    eqPreset_ = -1;
    saveEq();
}

void PlayerWidget::loadEq() {
    QSettings s("FMusic", "Player");
    const bool on = s.value("eq/enabled", false).toBool();
    player_.eq().setEnabled(on);
    eqBandCount_ = s.value("eq/bandCount", Equalizer::kBands).toInt();
    if (eqBandCount_ != 10 && eqBandCount_ != 20) eqBandCount_ = 10;
    player_.eq().setBandCount(eqBandCount_);
    eqPreset_ = s.value("eq/preset", 0).toInt();
    for (int i = 0; i < eqBandCount_; ++i) {
        const float db = s.value(QString("eq/band_%1").arg(i), 0.0).toFloat();
        player_.eq().setGain(i, db);
    }
}

void PlayerWidget::saveEq() {
    QSettings s("FMusic", "Player");
    s.setValue("eq/enabled", player_.eq().enabled());
    s.setValue("eq/bandCount", eqBandCount_);
    s.setValue("eq/preset", eqPreset_);
    for (int i = 0; i < eqBandCount_; ++i)
        s.setValue(QString("eq/band_%1").arg(i), player_.eq().gain(i));
}

void PlayerWidget::computeLayout() {
    const double W = width(), H = height();
    const double targetDock = dockCollapsed_ ? 1.f : 0.f;
    dockAnim_ += ((1.f - targetDock) - dockAnim_) * 0.25f;
    const double activeSidebarW = 14.0 + (kSidebarW - 14.0) * dockAnim_;
    const double panelW = std::clamp(W * 0.46, 360.0, 520.0);
    mainW_ = W - activeSidebarW - panelW * panelAnim_;
    mainX_ = activeSidebarW;

    const double availH = H - 250.0;
    const double artSide = std::clamp(std::min(mainW_ * 0.50, availH), 160.0, 400.0);
    const double cx = mainX_ + mainW_ / 2;
    const double cy = 34.0 + artSide / 2;
    artRect_ = QRectF(cx - artSide / 2, cy - artSide / 2, artSide, artSide);

    // Khoảng cách an toàn để tia sóng nhạc không bao giờ chạm tới chữ
    const double specPad = setSpectrum_ ? (artSide * 0.16 + 24.0) : 24.0;
    titleY_ = artRect_.bottom() + specPad;
    progRect_ = QRectF(cx - std::min(mainW_ * 0.72, 440.0) / 2, titleY_ + 58.0, std::min(mainW_ * 0.72, 440.0), 24.0);

    const double ccy = progRect_.bottom() + 38.0;
    playRect_ = QRectF(cx - 30, ccy - 30, 60, 60);
    prevRect_ = QRectF(cx - 104, ccy - 22, 44, 44);
    nextRect_ = QRectF(cx + 60, ccy - 22, 44, 44);
    shufRect_ = QRectF(cx - 170, ccy - 18, 36, 36);
    repRect_  = QRectF(cx + 134, ccy - 18, 36, 36);

    openRect_ = QRectF();
    fmusicBtnRect_ = QRectF(16, 18, 44, 44);
    panelRect_ = QRectF(W - panelW * panelAnim_ + 4, 18, panelW - 22, H - 36);
    for (int k = 0; k < 6; ++k) navRects_[k] = QRectF(14, 76 + k * 60, kSidebarW - 28, 54);
}

void PlayerWidget::ensureShadow() {
    const int art = int(artRect_.width());
    if (art == shadowArt_ && !shadowPix_.isNull()) return;
    shadowArt_ = art;
    shadowPad_ = int(art * 0.18);
    const int full = art + 2 * shadowPad_;
    QImage sh(full, full, QImage::Format_ARGB32_Premultiplied);
    sh.fill(Qt::transparent);
    {
        QPainter q(&sh);
        q.setRenderHint(QPainter::Antialiasing);
        q.setPen(Qt::NoPen);
        q.setBrush(QColor(0, 0, 0, 150));
        q.drawRoundedRect(QRectF(shadowPad_, shadowPad_ + art * 0.06, art, art), art * kCorner, art * kCorner);
    }
    boxBlur(sh, int(art * 0.08), 3);
    shadowPix_ = QPixmap::fromImage(sh);
}

// ------------------------------- vẽ giao diện -------------------------------

void PlayerWidget::paintEvent(QPaintEvent*) {
    const qint64 now = clock_.elapsed();
    dt_ = lastMs_ == 0 ? 0.016 : std::clamp(double(now - lastMs_) / 1000.0, 0.001, 0.1);
    lastMs_ = now;
    const double t = double(now) / 1000.0;

    // v1.3: Hoạt ảnh siêu mượt dùng hệ số exp(-k*dt) độc lập tốc độ khung hình
    auto smoothStep = [&](double k) { return float(1.0 - std::exp(-k * dt_)); };
    bgAngle_ += float(dt_ * 3.5);
    if (bgAngle_ > 3600.f) bgAngle_ -= 3600.f;

    float bands[kBands] = {0};
    const float bass = player_.spectrum(bands);
    bassSmooth_ += (bass - bassSmooth_) * smoothStep(14.0);

    const float target = setCoverZoom_ ? (player_.playing() ? 1.0f : 0.88f) : 1.0f;
    artScale_ += (target - artScale_) * smoothStep(11.0);
    bgFade_ = std::min(1.f, bgFade_ + float(dt_ / 0.85));

    const float panelTarget = panel_ != Panel::None ? 1.f : 0.f;
    panelAnim_ += (panelTarget - panelAnim_) * smoothStep(13.0);
    if (std::abs(panelTarget - panelAnim_) < 0.002f) panelAnim_ = panelTarget;

    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    computeLayout();
    drawBackground(p, t);
    drawArtAndSpectrum(p, bands);
    drawTexts(p);
    drawProgress(p);
    drawControls(p);
    drawSidebar(p);
    drawPanel(p);
}

// v1.1: Ambient Background xoay 2 lớp counter-rotating mịn màng như iOS
void PlayerWidget::drawBackdrop(QPainter& p, const QPixmap& pix, double t, double opacity) {
    if (pix.isNull() || opacity <= 0.0) return;
    const double W = width(), H = height(), S = std::max(W, H) * 1.65;
    p.save();
    p.setOpacity(opacity);
    // Lớp 1: xoay thuận với trôi dạt nhẹ
    p.translate(W / 2 + std::sin(t * 0.06) * W * 0.03, H / 2 + std::cos(t * 0.04) * H * 0.03);
    p.rotate(bgAngle_ * 0.35f + std::sin(t * 0.03) * 6.0);
    p.drawPixmap(QRectF(-S / 2, -S / 2, S, S), pix, QRectF(pix.rect()));
    // Lớp 2: xoay ngược, tỷ lệ lớn hơn để màu loang trộn
    p.setOpacity(opacity * 0.55);
    p.rotate(-bgAngle_ * 0.55f + 45.0);
    p.scale(1.22, 1.22);
    p.drawPixmap(QRectF(-S / 2, -S / 2, S, S), pix, QRectF(pix.rect()));
    p.restore();
}

void PlayerWidget::drawBackground(QPainter& p, double t) {
    if (lightMode_) {
        p.fillRect(rect(), QColor(242, 244, 248));
        if (setAmbient_ && !bg_.isNull()) {
            if (bgFade_ < 1.f) drawBackdrop(p, bgPrev_, t, 0.35);
            drawBackdrop(p, bg_, t, 0.35 * bgFade_);
            p.fillRect(rect(), QColor(245, 247, 250, 160));
        }
        return;
    }
    p.fillRect(rect(), QColor(6, 6, 9));
    if (setAmbient_ && !bg_.isNull()) {
        if (bgFade_ < 1.f) drawBackdrop(p, bgPrev_, t, 1.0);
        drawBackdrop(p, bg_, t, bgFade_);
        p.fillRect(rect(), QColor(0, 0, 0, 128));
    } else {
        QLinearGradient base(0, 0, width(), height());
        base.setColorAt(0, QColor(14, 14, 18));
        base.setColorAt(1, QColor(4, 4, 6));
        p.fillRect(rect(), base);
    }
    QLinearGradient g(0, 0, 0, height());
    g.setColorAt(0.0, QColor(0, 0, 0, 30));
    g.setColorAt(1.0, QColor(0, 0, 0, 150));
    p.fillRect(rect(), g);
}

void PlayerWidget::drawArtAndSpectrum(QPainter& p, const float* bands) {
    if (!setShowCover_ && !setSpectrum_) return;
    ensureShadow();
    const double s = artScale_ * (1.0 + 0.02 * bassSmooth_);        // nhịp bass làm ảnh "thở" nhẹ
    const QPointF c = artRect_.center();
    const double art = artRect_.width();

    p.save();
    p.translate(c);
    p.scale(s, s);
    p.translate(-c);

    if (setShowCover_) {
        // Drop shadow
        if (!shadowPix_.isNull()) {
            p.drawPixmap(QPointF(artRect_.left() - shadowPad_, artRect_.top() - shadowPad_ + art * 0.06), shadowPix_);
        }

        // Ảnh bìa
        if (!cover_.isNull()) {
            p.drawPixmap(artRect_, cover_, QRectF(cover_.rect()));
        }

        // Viền trắng mờ quanh bìa
        p.setPen(QPen(QColor(255, 255, 255, 28), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(artRect_, art * kCorner, art * kCorner);
    } else if (setSpectrum_) {
        // Khung kính tối mờ khi tắt ảnh bìa nhưng vẫn bật sóng âm
        p.setPen(QPen(QColor(255, 255, 255, 36), 1.2));
        p.setBrush(QColor(255, 255, 255, 14));
        p.drawRoundedRect(artRect_, art * kCorner, art * kCorner);
        p.setBrush(Qt::NoBrush);
    }

    // Spectrum ring (96 radial bars - độc lập với ảnh bìa)
    if (setSpectrum_) {
        const double gap = art * 0.025, maxLen = art * 0.10;
        const QRectF ring = artRect_.adjusted(-gap, -gap, gap, gap);
        const double r = art * kCorner + gap;
        const double P = 2 * (ring.width() - 2 * r) + 2 * (ring.height() - 2 * r) + 2 * kPi * r;
        const int N = 96;
        const double bw = std::max(2.0, P / N * 0.52);

        for (int pass = 0; pass < 2; ++pass) {
            QPen pen(Qt::white, pass == 0 ? bw * 2.4 : bw, Qt::SolidLine, Qt::RoundCap);
            for (int k = 0; k < N; ++k) {
                const double f = (k + 0.5) / N;
                const double g = std::abs(f - 0.5) * 2.0;
                const double x = g * (kBands - 1);
                const int i0 = int(x), i1 = std::min(i0 + 1, kBands - 1);
                const double v = bands[i0] * (1.0 - (x - i0)) + bands[i1] * (x - i0);
                const PerimPt pt = perimeterPoint(ring, r, P * f);
                const double len = 3.0 + std::pow(v, 1.2) * maxLen;
                pen.setColor(QColor(255, 255, 255, pass == 0 ? int(38 * v) : int(70 + 160 * v)));
                p.setPen(pen);
                p.drawLine(pt.p, pt.p + pt.n * len);
            }
        }
    }
    p.restore();
}

void PlayerWidget::drawTexts(QPainter& p) {
    const double cx = mainX_ + mainW_ / 2, art = artRect_.width();
    const double tw = std::min(mainW_ - 40, std::max(art * 1.5, 320.0));
    QFont tf = uiFontWeight(int(std::max(18.0, art * 0.055)), QFont::Bold);
    QFont af = uiFontWeight(int(std::max(15.0, art * 0.042)), QFont::Medium);
    const QColor fg = lightMode_ ? QColor(20, 22, 28, 240) : QColor(255, 255, 255, 242);
    const QColor fgSub = lightMode_ ? QColor(70, 76, 90, 195) : QColor(255, 255, 255, 165);

    p.setFont(tf);
    p.setPen(fg);
    p.drawText(QRectF(cx - tw / 2, titleY_, tw - 38, tf.pixelSize() * 1.5), Qt::AlignCenter,
               QFontMetrics(tf).elidedText(title_, Qt::ElideRight, int(tw - 38)));

    // Nút "..." nằm bên phải phần Title, phía trên thanh thời gian
    analyzerBtnRect_ = QRectF(cx + tw / 2 - 32, titleY_ + 2, 30, 30);
    QColor btnTint = accentColor();
    btnTint.setAlpha(panel_ == Panel::Analyzer ? 225 : 64);
    p.setPen(Qt::NoPen);
    p.setBrush(btnTint);
    p.drawEllipse(analyzerBtnRect_);
    p.setPen(panel_ == Panel::Analyzer ? Qt::white : accentColor());
    p.setFont(uiFont(12, true));
    p.drawText(analyzerBtnRect_, Qt::AlignCenter, QStringLiteral("•••"));

    p.setFont(af);
    p.setPen(fgSub);
    p.drawText(QRectF(cx - tw / 2, titleY_ + tf.pixelSize() * 1.45, tw, af.pixelSize() * 1.4), Qt::AlignCenter,
               QFontMetrics(af).elidedText(artist_, Qt::ElideRight, int(tw)));

    if (!formatBadge_.isEmpty()) {
        QFont bf = uiFontWeight(11, QFont::DemiBold);
        const QFontMetrics fm(bf);
        const double bw = std::min(tw, fm.horizontalAdvance(formatBadge_) + 20.0);
        const QRectF pill(cx - bw / 2.0, titleY_ + tf.pixelSize() * 1.45 + af.pixelSize() * 1.38, bw, 19);
        p.setPen(Qt::NoPen);
        p.setBrush(lightMode_ ? QColor(0, 0, 0, 18) : QColor(255, 255, 255, 26));
        p.drawRoundedRect(pill, 9.5, 9.5);
        p.setFont(bf);
        p.setPen(lightMode_ ? QColor(28, 32, 42, 220) : QColor(255, 255, 255, 200));
        p.drawText(pill, Qt::AlignCenter, formatBadge_);
        p.setBrush(Qt::NoBrush);
    }
}

void PlayerWidget::drawProgress(QPainter& p) {
    const double dur = player_.duration();
    const double pos = dragging_ ? dragPos_ : player_.position();
    const double frac = dur > 0 ? std::clamp(pos / dur, 0.0, 1.0) : 0.0;
    const float want = (dragging_ || hoverProg_) ? 9.f : 5.f;
    progThick_ += (want - progThick_) * float(1.0 - std::exp(-18.0 * dt_));

    const double cy = progRect_.center().y(), h = progThick_;
    const QRectF track(progRect_.left(), cy - h / 2, progRect_.width(), h);
    p.setPen(Qt::NoPen);
    p.setBrush(lightMode_ ? QColor(0, 0, 0, 38) : QColor(255, 255, 255, 64));
    p.drawRoundedRect(track, h / 2, h / 2);
    QRectF fill = track;
    fill.setWidth(std::max(h, track.width() * frac));
    if (frac > 0) {
        QColor acc = accentColor();
        acc.setAlpha(240);
        p.setBrush(acc);
        p.drawRoundedRect(fill, h / 2, h / 2);
    }
    QFont f("Segoe UI");
    f.setPixelSize(12);
    p.setFont(f);
    p.setPen(lightMode_ ? QColor(45, 50, 62, 210) : QColor(255, 255, 255, 160));
    p.drawText(QRectF(track.left(), cy + 10, 80, 18), Qt::AlignLeft, formatTime(pos));
    p.drawText(QRectF(track.right() - 80, cy + 10, 80, 18), Qt::AlignRight,
               dur > 0 ? "-" + formatTime(dur - pos) : QString("-:--"));
}

void PlayerWidget::drawControls(QPainter& p) {
    const QColor col = lightMode_ ? QColor(24, 28, 36, 240) : QColor(255, 255, 255, 235);
    p.setPen(QPen(col, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(col);

    auto skip = [&](QPointF c, bool forward) {
        const double d = forward ? 1.0 : -1.0, w = 15, h = 22;
        const double start = c.x() - d * w * 0.975;
        for (int i = 0; i < 2; ++i) {
            const double x0 = start + d * i * w * 0.95;
            QPainterPath path;
            path.moveTo(x0, c.y() - h / 2);
            path.lineTo(x0, c.y() + h / 2);
            path.lineTo(x0 + d * w, c.y());
            path.closeSubpath();
            p.drawPath(path);
        }
    };
    skip(prevRect_.center(), false);
    skip(nextRect_.center(), true);

    const QPointF c = playRect_.center();
    if (player_.playing()) {
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(QRectF(c.x() - 15, c.y() - 16, 10, 32), 3, 3);
        p.drawRoundedRect(QRectF(c.x() + 5, c.y() - 16, 10, 32), 3, 3);
    } else {
        QPainterPath tri;
        tri.moveTo(c.x() - 11, c.y() - 17);
        tri.lineTo(c.x() - 11, c.y() + 17);
        tri.lineTo(c.x() + 18, c.y());
        tri.closeSubpath();
        p.drawPath(tri);
    }

    auto toggleGlyph = [&](const QRectF& r, const QString& g, bool on, const QString& badge) {
        QFont f("Segoe UI Symbol");
        f.setPixelSize(24);
        p.setFont(f);
        p.setPen(on ? accentColor() : QColor(255, 255, 255, 105));
        p.drawText(r, Qt::AlignCenter, g);
        if (!badge.isEmpty()) {
            p.setFont(uiFont(11, true));
            p.drawText(QRectF(r.right() - 12, r.top() - 2, 12, 14), Qt::AlignCenter, badge);
        }
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(accentColor());
            p.drawEllipse(QPointF(r.center().x(), r.bottom() + 2), 2.2, 2.2);
            p.setBrush(Qt::NoBrush);
        }
    };
    toggleGlyph(shufRect_, QStringLiteral("⇄"), shuffle_, QString());
    toggleGlyph(repRect_, QStringLiteral("↻"), repeat_ != 0, repeat_ == 2 ? QStringLiteral("1") : QString());
}

// v1.1: Thứ tự Sidebar chuẩn: [Đang phát] -> [Lời] -> [Danh sách] -> [EQ] -> [Cài đặt]
void PlayerWidget::drawSidebar(QPainter& p) {
    QColor acc = accentColor();
    if (!dockCollapsed_ && dockAnim_ > 0.1f) {
        p.save();
        p.setOpacity(dockAnim_);
        const QRectF dockRect(8, 12, kSidebarW - 16, height() - 24);
        QColor dockBase = lightMode_ ? QColor(246, 248, 252, 220) : QColor(18, 18, 24, 195);
        QColor barTint = acc;
        barTint.setAlpha(28);
        p.setPen(QPen(lightMode_ ? QColor(0, 0, 0, 26) : QColor(255, 255, 255, 30), 1));
        p.setBrush(dockBase);
        p.drawRoundedRect(dockRect, 22, 22);
        p.setPen(Qt::NoPen);
        p.setBrush(barTint);
        p.drawRoundedRect(dockRect, 22, 22);
        p.restore();
    }

    // Nút icon FMusic bo tròn viền vuông (nhấn để thu gọn / mở rộng thanh dock)
    p.setPen(QPen(acc, 1.5));
    QColor logoFill = acc;
    logoFill.setAlpha(dockCollapsed_ ? 210 : 48);
    p.setBrush(logoFill);
    p.drawRoundedRect(fmusicBtnRect_, 12, 12);
    p.setPen(dockCollapsed_ ? Qt::white : acc);
    p.setFont(uiFont(12, true));
    p.drawText(fmusicBtnRect_, Qt::AlignCenter, QStringLiteral("FM"));

    if (dockCollapsed_ || dockAnim_ < 0.35f) return;

    static const char* const labels[6] = { "Đang phát", "Lời", "Danh sách", "EQ", "Tiện ích", "Cài đặt" };
    static const Panel navPanels[6] = {
        Panel::None, Panel::Lyrics, Panel::Queue, Panel::Eq, Panel::Extensions, Panel::Settings
    };

    for (int k = 0; k < 6; ++k) {
        const QRectF r = navRects_[k];
        const bool on = panel_ == navPanels[k];
        if (on) {
            QColor pill = acc;
            pill.setAlpha(78);
            p.setPen(Qt::NoPen);
            p.setBrush(pill);
            p.drawRoundedRect(r, 16, 16);
            p.setBrush(Qt::NoBrush);
        }
        QColor col = acc;
        col.setAlpha(on ? 255 : 198);
        const QPointF c(r.center().x(), r.top() + 20);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(col, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        switch (k) {
        case 0: {                                           // nốt nhạc
            p.setBrush(col);
            p.drawEllipse(c + QPointF(-5, 6), 4.5, 3.6);
            p.drawEllipse(c + QPointF(7, 3), 4.5, 3.6);
            p.setBrush(Qt::NoBrush);
            p.drawLine(c + QPointF(-1, 5), c + QPointF(-1, -8));
            p.drawLine(c + QPointF(11, 2), c + QPointF(11, -11));
            p.drawLine(c + QPointF(-1, -8), c + QPointF(11, -11));
            break;
        }
        case 1:                                             // lời: dấu trích dẫn "Lời"
            p.setFont(uiFont(26, true));
            p.setPen(col);
            p.drawText(QRectF(c.x() - 16, c.y() - 15, 32, 34), Qt::AlignCenter, QStringLiteral("“"));
            break;
        case 2:                                             // danh sách: 3 vạch
            for (int i = 0; i < 3; ++i) {
                p.drawLine(c + QPointF(-3, -7 + i * 7), c + QPointF(10, -7 + i * 7));
                p.drawPoint(c + QPointF(-10, -7 + i * 7));
            }
            break;
        case 3:                                             // EQ: 3 thanh trượt
            for (int i = 0; i < 3; ++i) {
                const double x = c.x() - 8 + i * 8, ky = c.y() + (i == 1 ? -5 : (i == 0 ? 3 : 0));
                p.drawLine(QPointF(x, c.y() - 10), QPointF(x, c.y() + 10));
                p.setBrush(col);
                p.drawEllipse(QPointF(x, ky), 2.8, 2.8);
                p.setBrush(Qt::NoBrush);
            }
            break;
        case 4: {                                           // Tiện ích: khối ghép
            p.drawRoundedRect(QRectF(c.x() - 9, c.y() - 9, 8, 8), 2, 2);
            p.drawRoundedRect(QRectF(c.x() + 1, c.y() - 9, 8, 8), 2, 2);
            p.drawRoundedRect(QRectF(c.x() - 9, c.y() + 1, 8, 8), 2, 2);
            p.drawRoundedRect(QRectF(c.x() + 2, c.y() + 2, 7, 7), 2, 2);
            break;
        }
        default:                                            // bánh răng cài đặt
            p.drawEllipse(c, 4.5, 4.5);
            for (int i = 0; i < 8; ++i) {
                const double a = i * 3.14159265358979 / 4;
                p.drawLine(c + QPointF(std::cos(a) * 8, std::sin(a) * 8), c + QPointF(std::cos(a) * 11, std::sin(a) * 11));
            }
            p.drawEllipse(c, 8, 8);
            break;
        }
        p.setFont(uiFont(10, on));
        p.setPen(col);
        p.drawText(QRectF(r.left() - 4, r.top() + 36, r.width() + 8, 16), Qt::AlignCenter, QString::fromUtf8(labels[k]));
    }
    p.setBrush(Qt::NoBrush);
}

void PlayerWidget::drawPanel(QPainter& p) {
    if (panelAnim_ <= 0.005f) return;
    p.save();
    p.setOpacity(panelAnim_);
    // Nền kính mờ của panel + phối màu nhạt
    QColor panelBase = lightMode_ ? QColor(248, 250, 253, 230) : QColor(18, 18, 24, 215);
    QColor panelTint = accentColor();
    panelTint.setAlpha(lightMode_ ? 24 : 28);
    p.setPen(QPen(lightMode_ ? QColor(0, 0, 0, 26) : QColor(255, 255, 255, 30), 1));
    p.setBrush(panelBase);
    p.drawRoundedRect(panelRect_, 18, 18);
    p.setPen(Qt::NoPen);
    p.setBrush(panelTint);
    p.drawRoundedRect(panelRect_, 18, 18);

    switch (shownPanel_) {
    case Panel::Lyrics:     drawLyrics(p);     break;
    case Panel::Queue:      drawQueue(p);      break;
    case Panel::Eq:         drawEq(p);         break;
    case Panel::Extensions: drawExtensions(p); break;
    case Panel::Settings:   drawSettings(p);   break;
    case Panel::Analyzer:   drawAnalyzer(p);   break;
    default: break;
    }
    p.restore();
}

// ---- Lời bài hát ----
void PlayerWidget::layoutLyrics(double width) {
    const QFontMetrics fmMain(uiFontWeight(26, QFont::ExtraBold));
    const QFontMetrics fmSub(uiFontWeight(15, QFont::Bold));
    const auto& lines = lyrics_.lines();
    lyricH_.resize(int(lines.size()));
    lyricY_.resize(int(lines.size()));
    double y = 0.0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const QString s = fromUtf8(lines[i].text);
        const QString tr = setShowTranslit_ ? fromUtf8(lines[i].translit) : QString();
        double h = s.isEmpty() ? fmMain.height() * 0.6
                               : fmMain.boundingRect(QRect(0, 0, int(width), 1000), Qt::TextWordWrap, s).height() + 8.0;
        if (!tr.isEmpty()) {
            h += fmSub.boundingRect(QRect(0, 0, int(width), 1000), Qt::TextWordWrap, tr).height() + 4.0;
        }
        h += 12.0;
        lyricH_[int(i)] = h;
        lyricY_[int(i)] = y;
        y += h;
    }
    lyricTotalH_ = y;
    lyricLayoutW_ = int(width);
}

void PlayerWidget::drawLyrics(QPainter& p) {
    const QRectF in = panelInner();
    if (int(in.width()) != lyricLayoutW_) layoutLyrics(in.width());

    // Header + nút bật/tắt phiên âm [文A]
    const QColor fg = lightMode_ ? QColor(20, 22, 28, 240) : QColor(255, 255, 255, 240);
    const QColor fgSub = lightMode_ ? QColor(70, 76, 90, 200) : QColor(255, 255, 255, 160);
    p.setPen(fg);
    p.setFont(uiFont(20, true));
    p.drawText(QRectF(in.left(), in.top(), in.width() * 0.6, 32), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Lời bài hát"));
    lyricTranslitRect_ = QRectF(in.right() - 88, in.top() + 2, 88, 28);
    p.setPen(Qt::NoPen);
    p.setBrush(setShowTranslit_ ? accentColor() : (lightMode_ ? QColor(0, 0, 0, 24) : QColor(255, 255, 255, 38)));
    p.drawRoundedRect(lyricTranslitRect_, 14, 14);
    p.setBrush(Qt::NoBrush);
    p.setPen(setShowTranslit_ ? Qt::white : fg);
    p.setFont(uiFontWeight(12, QFont::Bold));
    p.drawText(lyricTranslitRect_, Qt::AlignCenter, QStringLiteral("文A Phiên âm"));

    const auto& lines = lyrics_.lines();
    if (lines.empty()) {
        p.setPen(QColor(255, 255, 255, 120));
        p.setFont(uiFont(15));
        p.drawText(in, Qt::AlignCenter | Qt::TextWordWrap,
                   QStringLiteral("Không có lời bài hát\nThêm tệp .lrc cùng tên cạnh tệp nhạc hoặc dùng tệp có lời nhúng"));
        return;
    }

    const double curT = player_.position() + setLyricOffsetMs_ / 1000.0;
    int curIdx = -1;
    if (lyrics_.synced()) {
        for (int i = 0; i < int(lines.size()); ++i)
            if (lines[size_t(i)].time <= curT) curIdx = i; else break;
    }

    // Tự cuộn mượt
    if (lyricSnap_ && curIdx >= 0 && curIdx < lyricY_.size()) {
        const double targetY = lyricY_[curIdx] - (in.height() - 56.0) * 0.35;
        lyricScroll_ += (targetY - lyricScroll_) * (1.0 - std::exp(-6.5 * dt_));
    }
    if (lyricManual_ > 0.0) {
        lyricManual_ -= dt_;
        if (lyricManual_ <= 0.0) lyricSnap_ = true;
    }

    const double top = listTop();
    p.save();
    p.setClipRect(QRectF(in.left(), top - 6, in.width(), in.bottom() - top + 6));
    for (int i = 0; i < int(lines.size()); ++i) {
        const double y = top + lyricY_[i] - lyricScroll_;
        if (y + lyricH_[i] < top - 8 || y > in.bottom()) continue;

        const bool act = (i == curIdx);
        const QFont mainF = uiFontWeight(act ? 26 : 22, act ? QFont::ExtraBold : QFont::Bold);
        p.setFont(mainF);
        p.setPen(act ? QColor(255, 255, 255, 255) : QColor(255, 255, 255, 92));
        const QString s = fromUtf8(lines[size_t(i)].text);
        const QString displayText = s.isEmpty() ? QStringLiteral("♪") : s;
        const QRect mainBounds = QFontMetrics(mainF).boundingRect(
            QRect(0, 0, int(in.width()), 1000), Qt::TextWordWrap, displayText);
        p.drawText(QRectF(in.left(), y, in.width(), mainBounds.height() + 6),
                   Qt::AlignLeft | Qt::TextWordWrap, displayText);

        if (setShowTranslit_ && !lines[size_t(i)].translit.empty()) {
            const QString tr = fromUtf8(lines[size_t(i)].translit);
            const QFont subF = uiFontWeight(act ? 15 : 13, QFont::Bold);
            p.setFont(subF);
            p.setPen(act ? QColor(255, 255, 255, 195) : QColor(255, 255, 255, 68));
            const double subY = y + mainBounds.height() + 6.0;
            p.drawText(QRectF(in.left(), subY, in.width(), std::max(18.0, lyricH_[i] - mainBounds.height() - 6.0)),
                       Qt::AlignLeft | Qt::TextWordWrap, tr);
        }
    }
    p.restore();
}

// ---- Danh sách phát ----
void PlayerWidget::drawQueue(QPainter& p) {
    const QRectF in = panelInner();
    const QVector<int> vis = filteredQueueIndices();
    const QColor fg = lightMode_ ? QColor(20, 22, 28, 240) : QColor(255, 255, 255, 240);
    const QColor fgSub = lightMode_ ? QColor(70, 76, 90, 200) : QColor(255, 255, 255, 130);
    p.setPen(fg);
    p.setFont(uiFont(20, true));
    p.drawText(QRectF(in.left(), in.top(), in.width() * 0.42, 30), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Danh sách phát"));
    p.setPen(fgSub);
    p.setFont(uiFont(12));
    const QString countTxt = queueFilter_.isEmpty()
        ? QString("%1 bài").arg(playlist_.size())
        : QString("%1/%2 bài · \"%3\"").arg(vis.size()).arg(playlist_.size()).arg(queueFilter_);
    p.drawText(QRectF(in.left(), in.top() + 30, in.width() * 0.45, 20), Qt::AlignLeft | Qt::AlignVCenter, countTxt);

    auto pill = [&](const QRectF& r, const QString& text, bool active = false) {
        p.setPen(Qt::NoPen);
        p.setBrush(active ? accentColor() : (lightMode_ ? QColor(0, 0, 0, 22) : QColor(255, 255, 255, 45)));
        p.drawRoundedRect(r, 14, 14);
        p.setBrush(Qt::NoBrush);
        p.setPen(active ? Qt::white : fg);
        p.setFont(uiFont(12, true));
        p.drawText(r, Qt::AlignCenter, text);
    };
    pill(queueSearchRect(), QStringLiteral("Tìm"), !queueFilter_.isEmpty());
    pill(queueClearRect(), QStringLiteral("Xoá hết"));
    pill(queueAddRect(), QStringLiteral("Thêm"));

    const double top = listTop();
    if (playlist_.isEmpty() || vis.isEmpty()) {
        p.setPen(fgSub);
        p.setFont(uiFont(14));
        p.drawText(QRectF(in.left(), top, in.width(), 120), Qt::AlignCenter | Qt::TextWordWrap,
                   playlist_.isEmpty()
                       ? QStringLiteral("Chưa có bài hát\nNhấn “Thêm” hoặc kéo thả tệp nhạc vào cửa sổ")
                       : QStringLiteral("Không tìm thấy bài hát khớp từ khoá\nNhấn “Tìm” và để trống để hiện lại tất cả"));
        return;
    }

    p.save();
    p.setClipRect(QRectF(in.left() - 8, top, in.width() + 16, in.bottom() - top), Qt::IntersectClip);
    const QFontMetrics fmTitle(uiFont(15, true)), fmArtist(uiFont(13));
    for (int row = 0; row < vis.size(); ++row) {
        const int i = vis[row];
        const QRectF r(in.left(), top + row * kRowH - queueScroll_, in.width(), kRowH - 4);
        if (r.bottom() < top || r.top() > in.bottom()) continue;
        const Track& t = playlist_[i];
        if (i == index_ || i == hoverRow_) {
            QColor rowBg = accentColor();
            rowBg.setAlpha(i == index_ ? (lightMode_ ? 48 : 56) : (lightMode_ ? 22 : 24));
            p.setPen(Qt::NoPen);
            p.setBrush(rowBg);
            p.drawRoundedRect(r, 10, 10);
            p.setBrush(Qt::NoBrush);
        }
        p.setPen(i == index_ ? accentColor() : fgSub);
        if (i == index_) {
            QFont sf("Segoe UI Symbol"); sf.setPixelSize(16); p.setFont(sf);
            p.drawText(QRectF(r.left() + 6, r.top(), 28, r.height()), Qt::AlignCenter, QStringLiteral("♪"));
        } else {
            p.setFont(uiFont(13));
            p.drawText(QRectF(r.left() + 6, r.top(), 28, r.height()), Qt::AlignCenter, QString::number(i + 1));
        }

        const double tw = r.width() - 40 - 56;
        p.setFont(uiFont(15, true));
        p.setPen(i == index_ ? fg : fg);
        p.drawText(QRectF(r.left() + 40, r.top() + 8, tw, 22), Qt::AlignLeft | Qt::AlignVCenter,
                   fmTitle.elidedText(t.title, Qt::ElideRight, int(tw)));
        p.setFont(uiFont(13));
        p.setPen(fgSub);
        p.drawText(QRectF(r.left() + 40, r.top() + 30, tw, 18), Qt::AlignLeft | Qt::AlignVCenter,
                   fmArtist.elidedText(t.artist, Qt::ElideRight, int(tw)));

        p.setFont(uiFont(12));
        p.setPen(fgSub);
        p.drawText(QRectF(r.right() - 56, r.top(), 52, r.height()), Qt::AlignRight | Qt::AlignVCenter,
                   t.duration > 0 ? formatTime(t.duration) : QStringLiteral("--:--"));
    }
    p.restore();
}

// ---- Equalizer ----
void PlayerWidget::drawEq(QPainter& p) {
    const QRectF in = panelInner();
    Equalizer& eq = player_.eq();
    const bool on = eq.enabled();
    const QColor fg = lightMode_ ? QColor(20, 22, 28, 240) : QColor(255, 255, 255, 240);
    const QColor acc = accentColor();

    p.setPen(fg);
    p.setFont(uiFont(20, true));
    p.drawText(QRectF(in.left(), in.top(), in.width() * 0.4, 34), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Equalizer"));

    // Chọn chế độ 10 dải / 20 dải chi tiết
    eqModeRects_[0] = QRectF(in.right() - 186, in.top() + 4, 58, 26);
    eqModeRects_[1] = QRectF(in.right() - 124, in.top() + 4, 68, 26);
    for (int m = 0; m < 2; ++m) {
        const bool active = (m == 0 ? eqBandCount_ == 10 : eqBandCount_ == 20);
        p.setPen(Qt::NoPen);
        p.setBrush(active ? acc : (lightMode_ ? QColor(0, 0, 0, 22) : QColor(255, 255, 255, 36)));
        p.drawRoundedRect(eqModeRects_[m], 13, 13);
        p.setPen(active ? Qt::white : fg);
        p.setFont(uiFont(11, true));
        p.drawText(eqModeRects_[m], Qt::AlignCenter, m == 0 ? QStringLiteral("10 dải") : QStringLiteral("20 dải"));
    }

    // Công tắc bật/tắt
    const QRectF sw = eqToggleRect();
    p.setPen(Qt::NoPen);
    p.setBrush(on ? acc : (lightMode_ ? QColor(0, 0, 0, 48) : QColor(255, 255, 255, 70)));
    p.drawRoundedRect(sw, sw.height() / 2, sw.height() / 2);
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(on ? sw.right() - sw.height() / 2 : sw.left() + sw.height() / 2, sw.center().y()),
                  sw.height() / 2 - 3, sw.height() / 2 - 3);
    p.setBrush(Qt::NoBrush);

    // Presets sẵn
    p.setFont(uiFont(12, true));
    for (int i = 0; i < Equalizer::kPresetCount; ++i) {
        const QRectF r = presetRect(i);
        const bool act = (i == eqPreset_);
        p.setPen(Qt::NoPen);
        p.setBrush(act ? acc : (lightMode_ ? QColor(0, 0, 0, 22) : QColor(255, 255, 255, 38)));
        p.drawRoundedRect(r, 14, 14);
        p.setBrush(Qt::NoBrush);
        p.setPen(act ? Qt::white : fg);
        p.drawText(r, Qt::AlignCenter, QString::fromUtf8(Equalizer::presetName(i)));
    }

    // Đồ thị đường cong EQ (Mornye-style EQ Curve)
    {
        const QRectF curveBox(in.left(), in.top() + 116.0, in.width(), 64.0);
        QColor cBg = lightMode_ ? QColor(0, 0, 0, 14) : QColor(255, 255, 255, 16);
        p.setPen(QPen(lightMode_ ? QColor(0, 0, 0, 24) : QColor(255, 255, 255, 26), 1));
        p.setBrush(cBg);
        p.drawRoundedRect(curveBox, 12, 12);
        const QRectF cr = curveBox.adjusted(10, 8, -10, -8);
        p.setPen(QPen(lightMode_ ? QColor(0, 0, 0, 35) : QColor(255, 255, 255, 45), 1, Qt::DashLine));
        p.drawLine(QPointF(cr.left(), cr.center().y()), QPointF(cr.right(), cr.center().y()));

        const int nb = std::max(2, eqBandCount_);
        QPainterPath linePath;
        QVector<QPointF> pts;
        pts.reserve(nb);
        for (int k = 0; k < nb; ++k) {
            const double x = cr.left() + (double(k) / (nb - 1)) * cr.width();
            const double y = cr.top() + cr.height() * (1.0 - (eq.gain(k) + 12.0) / 24.0);
            pts.append(QPointF(x, y));
            if (k == 0) linePath.moveTo(x, y);
            else {
                const QPointF prev = pts[k - 1];
                const double mx = (prev.x() + x) * 0.5;
                linePath.cubicTo(mx, prev.y(), mx, y, x, y);
            }
        }
        QPainterPath fillPath = linePath;
        fillPath.lineTo(cr.right(), cr.center().y());
        fillPath.lineTo(cr.left(), cr.center().y());
        fillPath.closeSubpath();
        QColor fillCol = acc;
        fillCol.setAlpha(on ? 58 : 22);
        p.setPen(Qt::NoPen);
        p.setBrush(fillCol);
        p.drawPath(fillPath);

        QColor strokeCol = acc;
        strokeCol.setAlpha(on ? 240 : 110);
        p.setPen(QPen(strokeCol, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(linePath);
    }

    // 10 hoặc 20 thanh trượt dọc
    const EqGeom g = eqGeom();
    const int nBands = eqBandCount_;
    const double dim = on ? 1.0 : 0.45;
    const double zeroY = g.top + g.h / 2;
    const double trackW = nBands > 10 ? 2.6 : 4.0;
    const double knobR = nBands > 10 ? 5.8 : 8.5;
    p.setPen(QPen(QColor(255, 255, 255, int(40 * dim)), 1, Qt::DashLine));
    p.drawLine(QPointF(g.left + 6, zeroY), QPointF(g.left + g.colW * nBands - 6, zeroY));
    for (int k = 0; k < nBands; ++k) {
        const double x = g.left + (k + 0.5) * g.colW;
        const float db = eq.gain(k);
        const double ky = g.top + g.h * (1.0 - (db + 12.0) / 24.0);
        p.setPen(QPen(QColor(255, 255, 255, int(70 * dim)), trackW, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x, g.top), QPointF(x, g.top + g.h));
        p.setPen(QPen(QColor(255, 255, 255, int(235 * dim)), trackW, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x, zeroY), QPointF(x, ky));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, int(255 * dim)));
        p.drawEllipse(QPointF(x, ky), knobR, knobR);
        p.setBrush(Qt::NoBrush);
        if (nBands <= 10 || (k % 2 == 0) || k == eqDrag_) {
            p.setFont(uiFont(nBands > 10 ? 9 : 11));
            p.setPen(QColor(255, 255, 255, int(170 * dim)));
            p.drawText(QRectF(x - g.colW, g.top - 22, g.colW * 2, 16), Qt::AlignCenter,
                       (db > 0 ? "+" : "") + QString::number(double(db), 'f', std::abs(db - std::round(db)) > 0.01f ? 1 : 0));
        }
        if (nBands <= 10 || (k % 2 == 0)) {
            p.setFont(uiFont(nBands > 10 ? 9 : 11));
            p.setPen(QColor(255, 255, 255, 150));
            p.drawText(QRectF(x - g.colW, g.top + g.h + 12, g.colW * 2, 16), Qt::AlignCenter,
                       QString::fromUtf8(Equalizer::bandLabel(k, nBands)));
        }
    }

    // v1.1: Nút Lưu Preset FEQ và Tải FEQ + Tần số lấy mẫu
    eqSaveRect_ = QRectF(in.left() + 4, in.bottom() - 32, 92, 28);
    eqExportRect_ = QRectF(in.left() + 102, in.bottom() - 32, 92, 28);
    auto pillBtn = [&](const QRectF& r, const QString& title) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 38));
        p.drawRoundedRect(r, 14, 14);
        p.setBrush(Qt::NoBrush);
        p.setPen(QColor(255, 255, 255, 220));
        p.setFont(uiFont(11, true));
        p.drawText(r, Qt::AlignCenter, title);
    };
    pillBtn(eqSaveRect_, QStringLiteral("Lưu FEQ"));
    pillBtn(eqExportRect_, QStringLiteral("Tải FEQ"));

    const int rates[3] = { 44100, 48000, 96000 };
    const QString rateLabels[3] = { QStringLiteral("44.1k"), QStringLiteral("48k"), QStringLiteral("96k") };
    const double srW = 46.0;
    for (int i = 0; i < 3; ++i) {
        srRects_[i] = QRectF(in.right() - (3 - i) * (srW + 4) + 4, in.bottom() - 32, srW, 28);
        const bool act = (sampleRate_ == rates[i]);
        p.setPen(Qt::NoPen);
        p.setBrush(act ? QColor(52, 199, 89) : QColor(255, 255, 255, 38));
        p.drawRoundedRect(srRects_[i], 14, 14);
        p.setPen(act ? Qt::white : QColor(255, 255, 255, 200));
        p.setFont(uiFont(11, true));
        p.drawText(srRects_[i], Qt::AlignCenter, rateLabels[i]);
    }
}

// ------------------------------- Cài đặt -------------------------------

void PlayerWidget::closeEvent(QCloseEvent* e) {
    saveSettings();
    saveEq();
    QWidget::closeEvent(e);
}

void PlayerWidget::loadSettings(bool restoreQueue) {
    QSettings s("FMusic", "Player");
    if (!restoreQueue) {
        lightMode_ = s.value("ui/lightMode", false).toBool();
        autoCoverColor_ = s.value("ui/autoCoverColor", true).toBool();
        accentPalette_ = std::clamp(s.value("ui/accentPalette", 0).toInt(), 0, 9);
        resumeOnLaunch_ = s.value("playback/resumeOnLaunch", true).toBool();
        ytDirectEnabled_ = s.value("ext/ytDirectEnabled", true).toBool();
        extSearchEnabled_ = s.value("ext/searchEnabled", true).toBool();
        setAmbient_ = s.value("ui/ambient", true).toBool();
        setShowCover_ = s.value("ui/showCover", true).toBool();
        setSpectrum_ = s.value("ui/spectrum", true).toBool();
        setCoverZoom_ = s.value("ui/coverZoom", true).toBool();
        setShowTranslit_ = s.value("ui/showTranslit", true).toBool();
        setLyricOffsetMs_ = s.value("ui/lyricOffsetMs", 0.0).toDouble();
        volume_ = std::clamp(s.value("audio/volume", 1.0).toDouble(), 0.0, 1.0);
        sampleRate_ = s.value("audio/sampleRate", 44100).toInt();
        if (sampleRate_ != 44100 && sampleRate_ != 48000 && sampleRate_ != 96000) sampleRate_ = 44100;
        player_.setSampleRate(sampleRate_);
        shuffle_ = s.value("playback/shuffle", false).toBool();
        repeat_ = s.value("playback/repeat", 0).toInt();
        applyWindowTheme();
        return;
    }

    // Khôi phục danh sách phát từ đường dẫn đã lưu
    const QStringList paths = s.value("playlist/paths").toStringList();
    const int savedIdx = s.value("playlist/currentIndex", -1).toInt();
    const double savedPos = s.value("playlist/positionSec", 0.0).toDouble();
    const bool wasPlaying = s.value("playlist/wasPlaying", false).toBool();
    if (!paths.isEmpty()) {
        QStringList validPaths;
        for (const QString& p : paths) {
            if (!p.isEmpty() && (QFile::exists(p) || p.startsWith("http://") || p.startsWith("https://"))) {
                validPaths.append(p);
            }
        }
        if (!validPaths.isEmpty()) {
            addTracks(validPaths);
            if (savedIdx >= 0 && savedIdx < playlist_.size()) {
                loadIndex(savedIdx, resumeOnLaunch_ && wasPlaying);
                if (resumeOnLaunch_ && savedPos > 0.5) {
                    player_.seek(savedPos);
                }
            }
        }
    }
}

void PlayerWidget::saveSettings() {
    QSettings s("FMusic", "Player");
    s.setValue("ui/lightMode", lightMode_);
    s.setValue("ui/autoCoverColor", autoCoverColor_);
    s.setValue("ui/accentPalette", accentPalette_);
    s.setValue("playback/resumeOnLaunch", resumeOnLaunch_);
    s.setValue("ext/ytDirectEnabled", ytDirectEnabled_);
    s.setValue("ext/searchEnabled", extSearchEnabled_);
    s.setValue("ui/ambient", setAmbient_);
    s.setValue("ui/showCover", setShowCover_);
    s.setValue("ui/spectrum", setSpectrum_);
    s.setValue("ui/coverZoom", setCoverZoom_);
    s.setValue("ui/showTranslit", setShowTranslit_);
    s.setValue("ui/lyricOffsetMs", setLyricOffsetMs_);
    s.setValue("audio/volume", volume_);
    s.setValue("audio/sampleRate", sampleRate_);
    s.setValue("playback/shuffle", shuffle_);
    s.setValue("playback/repeat", repeat_);

    QStringList paths;
    paths.reserve(playlist_.size());
    for (const Track& t : playlist_) {
        if (!t.path.isEmpty()) paths.append(t.path);
    }
    s.setValue("playlist/paths", paths);
    s.setValue("playlist/currentIndex", index_);
    s.setValue("playlist/positionSec", player_.position());
    s.setValue("playlist/wasPlaying", player_.playing());
}

QColor PlayerWidget::accentColor() const {
    if (autoCoverColor_ && coverAccent_.isValid()) return coverAccent_;
    static const QColor kPalettes[10] = {
        QColor(52, 199, 89),   // Emerald
        QColor(10, 132, 255),  // Ocean
        QColor(50, 173, 230),  // Cyan
        QColor(94, 92, 230),   // Indigo
        QColor(175, 82, 222),  // Violet
        QColor(255, 55, 95),   // Rose
        QColor(255, 69, 58),   // Crimson
        QColor(255, 107, 74),  // Coral
        QColor(255, 159, 10),  // Sunset
        QColor(0, 199, 190)    // Mint
    };
    return kPalettes[std::clamp(accentPalette_, 0, 9)];
}

void PlayerWidget::applyWindowTheme() {
#ifdef Q_OS_WIN
    HWND hwnd = reinterpret_cast<HWND>(winId());
    if (hwnd) {
        BOOL dark = lightMode_ ? FALSE : TRUE;
        DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    }
#endif
}

void PlayerWidget::applyVolume() {
    if (!audioWorker_) return;
    const double vol = volume_;
    QMetaObject::invokeMethod(audioWorker_, [w = audioWorker_, vol] {
        w->setVolume(vol);
    }, Qt::QueuedConnection);
}

QRectF PlayerWidget::settingsRow(int i) const {
    const QRectF in = panelInner();
    return QRectF(in.left(), in.top() + 38.0 + i * 42.0, in.width(), 38.0);
}

void PlayerWidget::setSettingFromX(int row, double x) {
    const QRectF r = settingsRow(row);
    const double f = std::clamp((x - r.left()) / r.width(), 0.0, 1.0);
    if (row == 8) { volume_ = f; applyVolume(); }
    else if (row == 9) { setLyricOffsetMs_ = std::round((f * 4000.0 - 2000.0) / 50.0) * 50.0; }
}

void PlayerWidget::drawSettings(QPainter& p) {
    const QRectF in = panelInner();
    const QColor fg = lightMode_ ? QColor(20, 22, 28, 240) : QColor(255, 255, 255, 240);
    const QColor fgSub = lightMode_ ? QColor(70, 76, 90, 190) : QColor(255, 255, 255, 130);
    const QColor acc = accentColor();
    p.setPen(fg);
    p.setFont(uiFont(20, true));
    p.drawText(QRectF(in.left(), in.top(), in.width(), 32), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Cài đặt"));

    auto sw = [&](const QRectF& r, bool on) {
        p.setPen(Qt::NoPen);
        p.setBrush(on ? acc : (lightMode_ ? QColor(0, 0, 0, 50) : QColor(255, 255, 255, 70)));
        p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(on ? r.right() - r.height() / 2 : r.left() + r.height() / 2, r.center().y()),
                      r.height() / 2 - 3, r.height() / 2 - 3);
        p.setBrush(Qt::NoBrush);
    };
    auto label = [&](const QRectF& r, const QString& title, const QString& sub) {
        p.setPen(fg);
        p.setFont(uiFont(14, true));
        p.drawText(QRectF(r.left(), r.top(), r.width() - 56, 20), Qt::AlignLeft | Qt::AlignVCenter, title);
        if (!sub.isEmpty()) {
            p.setPen(fgSub);
            p.setFont(uiFont(11));
            p.drawText(QRectF(r.left(), r.top() + 20, r.width() - 56, 16), Qt::AlignLeft | Qt::AlignVCenter, sub);
        }
    };
    auto slider = [&](const QRectF& r, const QString& title, const QString& value, double frac) {
        p.setPen(fg);
        p.setFont(uiFont(13, true));
        p.drawText(QRectF(r.left(), r.top(), r.width() * 0.6, 18), Qt::AlignLeft | Qt::AlignVCenter, title);
        p.setPen(fgSub);
        p.setFont(uiFont(12));
        p.drawText(QRectF(r.right() - 110, r.top(), 110, 18), Qt::AlignRight | Qt::AlignVCenter, value);
        const QRectF tr(r.left(), r.bottom() - 12, r.width(), 5);
        p.setPen(Qt::NoPen);
        p.setBrush(lightMode_ ? QColor(0, 0, 0, 40) : QColor(255, 255, 255, 60));
        p.drawRoundedRect(tr, 2.5, 2.5);
        QRectF fill = tr;
        fill.setWidth(std::max(5.0, tr.width() * frac));
        p.setBrush(acc);
        p.drawRoundedRect(fill, 2.5, 2.5);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(tr.left() + tr.width() * frac, tr.center().y()), 7, 7);
        p.setBrush(Qt::NoBrush);
    };

    QRectF r = settingsRow(0);
    label(r, QStringLiteral("Giao diện sáng"), QStringLiteral("Chuyển nền Sáng / Tối đồng bộ cửa sổ"));
    sw(QRectF(r.right() - 44, r.center().y() - 12, 44, 24), lightMode_);

    r = settingsRow(1);
    label(r, QStringLiteral("Phối màu"), QString());
    static const QColor kPalCols[10] = {
        QColor(52, 199, 89), QColor(10, 132, 255), QColor(50, 173, 230), QColor(94, 92, 230), QColor(175, 82, 222),
        QColor(255, 55, 95), QColor(255, 69, 58), QColor(255, 107, 74), QColor(255, 159, 10), QColor(0, 199, 190)
    };
    for (int k = 0; k < 10; ++k) {
        paletteRects_[k] = QRectF(r.right() - (10 - k) * 22.0 + 2.0, r.center().y() - 9, 18, 18);
        p.setPen(accentPalette_ == k ? QPen(fg, 2) : Qt::NoPen);
        p.setBrush(kPalCols[k]);
        p.drawEllipse(paletteRects_[k]);
    }

    r = settingsRow(2);
    label(r, QStringLiteral("Phát tiếp từ lúc đóng app"), QStringLiteral("Lưu đúng giây đang phát khi thoát"));
    sw(QRectF(r.right() - 44, r.center().y() - 12, 44, 24), resumeOnLaunch_);

    r = settingsRow(3);
    label(r, QStringLiteral("Nghe trực tiếp YouTube Music"), QStringLiteral("Gói miễn phí, chọn kbps cao nhất"));
    sw(QRectF(r.right() - 44, r.center().y() - 12, 44, 24), ytDirectEnabled_);

    r = settingsRow(4);
    label(r, QStringLiteral("Tìm kiếm bằng Extension"), QStringLiteral("Bật hoặc tắt tìm từ gói tiện ích"));
    sw(QRectF(r.right() - 44, r.center().y() - 12, 44, 24), extSearchEnabled_);

    r = settingsRow(5);
    label(r, QStringLiteral("Xác thực YouTube Music"),
          extHost_.youtubeCookie().empty()
              ? QStringLiteral("Nhấn để xác minh không phải bot / dán Cookie")
              : QStringLiteral("Đã lưu Cookie phiên YouTube Music"));

    r = settingsRow(6);
    label(r, QStringLiteral("Nền ambient động"), QString());
    sw(QRectF(r.right() - 44, r.center().y() - 12, 44, 24), setAmbient_);

    r = settingsRow(7);
    label(r, QStringLiteral("Hiển thị ảnh bìa bài hát"), QString());
    sw(QRectF(r.right() - 44, r.center().y() - 12, 44, 24), setShowCover_);

    slider(settingsRow(8), QStringLiteral("Âm lượng"), QString("%1%").arg(int(std::round(volume_ * 100))), volume_);
    slider(settingsRow(9), QStringLiteral("Lệch thời gian lời"),
           QString("%1%2 ms").arg(setLyricOffsetMs_ > 0 ? "+" : "").arg(int(setLyricOffsetMs_)),
           (setLyricOffsetMs_ + 2000.0) / 4000.0);

    // Thông tin ứng dụng theo mẫu chuẩn
    r = settingsRow(10);
    p.setPen(QPen(lightMode_ ? QColor(0, 0, 0, 30) : QColor(255, 255, 255, 30), 1));
    p.drawLine(QPointF(r.left(), r.top() - 2), QPointF(r.right(), r.top() - 2));
    p.setPen(fg);
    p.setFont(uiFont(12, true));
    p.drawText(QRectF(r.left(), r.top() + 2, r.width(), 16), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Phiên bản: 1.5.0  ·  Trình giải mã: ") + QString::fromUtf8(AudioDecoder::backendName()));
    p.setPen(fgSub);
    p.setFont(uiFont(11));
    p.drawText(QRectF(r.left(), r.top() + 20, r.width(), 16), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("GitHub: https://github.com/HoanggTuann/FMusic"));
    p.drawText(QRectF(r.left(), r.top() + 36, r.width(), 16), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("v1.5.0: Màu tự động theo ảnh bìa, EQ Curve, YouTube SAPISIDHASH"));
}

void PlayerWidget::drawAnalyzer(QPainter& p) {
    const QRectF in = panelInner();
    const QColor fg = lightMode_ ? QColor(20, 22, 28, 240) : QColor(255, 255, 255, 240);
    const QColor acc = accentColor();
    p.setPen(fg);
    p.setFont(uiFont(20, true));
    p.drawText(QRectF(in.left(), in.top(), in.width(), 32), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Phân tích âm thanh"));

    static const char* const tabs[3] = { "Spectrum", "Spectrogram", "Scope" };
    const double tabW = (in.width() - 12.0) / 3.0;
    for (int m = 0; m < 3; ++m) {
        analyzerTabRects_[m] = QRectF(in.left() + m * (tabW + 6.0), in.top() + 42, tabW, 30);
        p.setPen(Qt::NoPen);
        p.setBrush(analyzerMode_ == m ? acc : QColor(255, 255, 255, 34));
        p.drawRoundedRect(analyzerTabRects_[m], 12, 12);
        p.setPen(Qt::white);
        p.setFont(uiFont(12, true));
        p.drawText(analyzerTabRects_[m], Qt::AlignCenter, QString::fromUtf8(tabs[m]));
    }

    const int effMax = (analyzerMaxFreq_ > 20000.f && sampleRate_ >= 96000) ? 48000 : 20000;
    p.setPen(fg);
    p.setFont(uiFont(12, true));
    p.drawText(QRectF(in.left(), in.top() + 80, 180, 24), Qt::AlignLeft | Qt::AlignVCenter,
               QString("Dải: 20 Hz - %1").arg(effMax >= 48000 ? "48 kHz" : "20 kHz"));

    analyzerFreqRect_ = QRectF(in.right() - 78, in.top() + 80, 78, 24);
    p.setPen(Qt::NoPen);
    p.setBrush(analyzerMaxFreq_ > 20000.f ? acc : QColor(255, 255, 255, 36));
    p.drawRoundedRect(analyzerFreqRect_, 12, 12);
    p.setPen(Qt::white);
    p.drawText(analyzerFreqRect_, Qt::AlignCenter, analyzerMaxFreq_ > 20000.f ? QStringLiteral("48 kHz") : QStringLiteral("20 kHz"));

    if (analyzerMode_ == 0) {
        analyzerBandRect_ = QRectF(in.right() - 162, in.top() + 80, 76, 24);
        QColor bt = acc; bt.setAlpha(72);
        p.setBrush(bt);
        p.drawRoundedRect(analyzerBandRect_, 12, 12);
        p.setPen(Qt::white);
        p.drawText(analyzerBandRect_, Qt::AlignCenter, QString("%1 dải").arg(analyzerBandCount_));
    } else {
        analyzerBandRect_ = QRectF();
    }

    const QRectF canvas(in.left(), in.top() + 114, in.width(), in.height() - 122);
    p.setPen(QPen(QColor(255, 255, 255, 28), 1));
    p.setBrush(QColor(8, 10, 14, 235));
    p.drawRoundedRect(canvas, 18, 18);

    const QRectF inner = canvas.adjusted(12, 12, -12, -26);
    if (analyzerMode_ == 0) {
        const int cnt = analyzerBandCount_;
        QVector<float> bands(cnt, 0.f);
        player_.analyzerFixedBands(bands.data(), cnt, float(effMax));
        const double step = inner.width() / cnt;
        const double bw = std::max(4.0, step - 4.0);
        p.setPen(Qt::NoPen);
        p.setBrush(acc);
        for (int i = 0; i < cnt; ++i) {
            const double h = std::max(4.0, double(bands[i]) * inner.height());
            p.drawRoundedRect(QRectF(inner.left() + i * step + 2.0, inner.bottom() - h, bw, h), 4, 4);
        }
        p.setPen(QColor(255, 255, 255, 160));
        p.setFont(uiFont(10));
        p.drawText(QRectF(inner.left(), canvas.bottom() - 22, 60, 16), Qt::AlignLeft, QStringLiteral("20 Hz"));
        p.drawText(QRectF(inner.center().x() - 30, canvas.bottom() - 22, 60, 16), Qt::AlignCenter, QStringLiteral("1 kHz"));
        p.drawText(QRectF(inner.right() - 60, canvas.bottom() - 22, 60, 16), Qt::AlignRight,
                   effMax >= 48000 ? QStringLiteral("48 kHz") : QStringLiteral("20 kHz"));
    } else if (analyzerMode_ == 1) {
        if (!spectroHistory_.isEmpty()) {
            const int cols = 72;
            const int bins = spectroHistory_.first().size();
            const double colW = inner.width() / cols;
            const double rowH = inner.height() / std::max(1, bins);
            p.setPen(Qt::NoPen);
            for (int x = 0; x < spectroHistory_.size(); ++x) {
                const auto& col = spectroHistory_[x];
                for (int b = 0; b < col.size(); ++b) {
                    const float v = std::clamp(col[b], 0.f, 1.f);
                    if (v > 0.02f) {
                        const int hue = int(std::max(0.f, (0.68f - v * 0.65f) * 360.f));
                        p.setBrush(QColor::fromHsv(hue, 230, int(65 + v * 190)));
                        p.drawRect(QRectF(inner.left() + x * colW, inner.bottom() - (b + 1) * rowH, colW + 0.8, rowH + 0.8));
                    }
                }
            }
        }
    } else {
        p.setPen(QPen(QColor(255, 255, 255, 45), 1));
        p.drawLine(QPointF(inner.left(), inner.center().y()), QPointF(inner.right(), inner.center().y()));
        QVector<float> samples(192, 0.f);
        player_.scopeSamples(samples.data(), samples.size());
        QPainterPath wave;
        for (int i = 0; i < samples.size(); ++i) {
            const double x = inner.left() + double(i) / (samples.size() - 1) * inner.width();
            const double y = inner.center().y() - std::clamp(double(samples[i]), -1.0, 1.0) * (inner.height() * 0.44);
            if (i == 0) wave.moveTo(x, y);
            else wave.lineTo(x, y);
        }
        p.setPen(QPen(acc, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(wave);
    }
}

// ------------------------------- Extensions (.spotiflac-ext & GitHub) -------------------------------

void PlayerWidget::initExtensions() {
    const QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/extensions");
    QDir().mkpath(root);
    extHost_.setStorageRoot(root.toUtf8().toStdString());
    extHost_.setHttpCallback([](const ExtHttpRequest& req) -> ExtHttpResponse {
        ExtHttpResponse out;
#ifdef Q_OS_WIN
        const QUrl qurl(fromUtf8(req.url));
        const std::wstring host = qurl.host().toStdWString();
        const bool isHttps = qurl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0;
        const INTERNET_PORT port = static_cast<INTERNET_PORT>(qurl.port(isHttps ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT));
        QString pathAndQuery = qurl.path(QUrl::FullyEncoded);
        if (pathAndQuery.isEmpty()) pathAndQuery = QStringLiteral("/");
        if (qurl.hasQuery()) pathAndQuery += QLatin1Char('?') + qurl.query(QUrl::FullyEncoded);
        const std::wstring wPath = pathAndQuery.toStdWString();
        const std::wstring wMethod = QString::fromStdString(req.method.empty() ? "GET" : req.method).toStdWString();

        HINTERNET hSession = WinHttpOpen(L"FMusic/1.3 (Windows)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) { out.error = "WinHttpOpen failed"; return out; }
        const int timeout = std::clamp(req.timeoutMs, 3000, 120000);
        WinHttpSetTimeouts(hSession, timeout, timeout, timeout, timeout);

        HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), port, 0);
        if (!hConnect) {
            WinHttpCloseHandle(hSession);
            out.error = "WinHttpConnect failed";
            return out;
        }
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, wMethod.c_str(), wPath.c_str(),
                                                nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                isHttps ? WINHTTP_FLAG_SECURE : 0);
        if (!hRequest) {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            out.error = "WinHttpOpenRequest failed";
            return out;
        }
        DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof(redirPolicy));

        std::wstring hdrBlock;
        for (const auto& kv : req.headers) {
            hdrBlock += QString::fromStdString(kv.first + ": " + kv.second + "\r\n").toStdWString();
        }
        const void* bodyPtr = req.body.empty() ? WINHTTP_NO_REQUEST_DATA : static_cast<const void*>(req.body.data());
        const DWORD bodyLen = static_cast<DWORD>(req.body.size());
        BOOL sent = WinHttpSendRequest(
            hRequest,
            hdrBlock.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdrBlock.c_str(),
            hdrBlock.empty() ? 0 : static_cast<DWORD>(hdrBlock.size()),
            const_cast<LPVOID>(bodyPtr), bodyLen, bodyLen, 0
        );
        if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
            out.error = "WinHTTP request failed (" + std::to_string(GetLastError()) + ")";
            WinHttpCloseHandle(hRequest);
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return out;
        }
        DWORD statusCode = 0, statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
        out.status = static_cast<int>(statusCode);

        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            std::vector<char> chunk(avail);
            DWORD read = 0;
            if (WinHttpReadData(hRequest, chunk.data(), avail, &read) && read > 0) {
                const auto* u = reinterpret_cast<const uint8_t*>(chunk.data());
                out.rawBytes.insert(out.rawBytes.end(), u, u + read);
                out.body.append(chunk.data(), read);
            } else break;
        }
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return out;
#else
        QNetworkAccessManager nam;
        QNetworkRequest qreq{QUrl(fromUtf8(req.url))};
        qreq.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        qreq.setTransferTimeout(std::clamp(req.timeoutMs, 3000, 30000));
        qreq.setRawHeader("User-Agent", "FMusic/1.3");
        for (const auto& kv : req.headers) {
            qreq.setRawHeader(QByteArray::fromStdString(kv.first), QByteArray::fromStdString(kv.second));
        }

        QNetworkReply* reply = nullptr;
        const std::string m = req.method.empty() ? "GET" : req.method;
        if (m == "POST") reply = nam.post(qreq, QByteArray::fromStdString(req.body));
        else if (m == "PUT") reply = nam.put(qreq, QByteArray::fromStdString(req.body));
        else reply = nam.get(qreq);

        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();

        out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError && out.status == 0) {
            out.error = reply->errorString().toUtf8().toStdString();
        }
        const QByteArray data = reply->readAll();
        out.rawBytes.assign(reinterpret_cast<const uint8_t*>(data.constData()),
                            reinterpret_cast<const uint8_t*>(data.constData()) + data.size());
        out.body.assign(data.constData(), size_t(data.size()));
        for (const auto& pair : reply->rawHeaderPairs()) {
            out.headers.emplace_back(pair.first.toStdString(), pair.second.toStdString());
        }
        reply->deleteLater();
        return out;
#endif
    });
    refreshExtensions();
}

void PlayerWidget::refreshExtensions() {
    extensions_ = extHost_.listExtensions();
    update();
}

void PlayerWidget::importExtArchive() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Nhập Extension (.spotiflac-ext)"), QString(),
        QStringLiteral("SpotiFLAC Extension (*.spotiflac-ext *.zip);;Tất cả (*)"));
    if (path.isEmpty()) return;
    auto r = extHost_.importArchiveFile(path.toUtf8().toStdString());
    extStatus_ = r.ok ? QString("Đã cài %1 extension").arg(r.imported.size()) : fromUtf8(r.error);
    refreshExtensions();
}

void PlayerWidget::importExtFromGitHub() {
    if (extBusy_) return;
    bool ok = false;
    const QString repo = QInputDialog::getText(
        this, QStringLiteral("Import Extension từ GitHub"),
        QStringLiteral("Nhập GitHub repo (owner/repo, URL repo, registry.json hoặc .spotiflac-ext):"),
        QLineEdit::Normal, QString(), &ok);
    if (!ok || repo.trimmed().isEmpty()) return;

    extBusy_ = true;
    extStatus_ = QStringLiteral("Đang tải extension từ GitHub...");
    update();
    const std::string target = repo.trimmed().toUtf8().toStdString();
    std::thread([this, target] {
        ExtImportResult res = extHost_.importFromGitHub(target);
        QMetaObject::invokeMethod(this, [this, res] {
            extBusy_ = false;
            extStatus_ = res.ok
                ? QString("Đã import %1 extension từ GitHub").arg(res.imported.size())
                : fromUtf8(res.error);
            refreshExtensions();
        }, Qt::QueuedConnection);
    }).detach();
}

void PlayerWidget::searchWithExtensions() {
    if (extBusy_ || extSearchQuery_.trimmed().isEmpty()) return;
    if (!ytDirectEnabled_ && !extSearchEnabled_) {
        extSearchResults_.clear();
        extStatus_ = QStringLiteral("Tìm kiếm trực tuyến đang tắt trong Cài đặt");
        update();
        return;
    }
    extBusy_ = true;
    extStatus_ = QStringLiteral("Đang tìm: ") + extSearchQuery_;
    update();
    const std::string q = extSearchQuery_.toUtf8().toStdString();
    const bool useYt = ytDirectEnabled_;
    const bool useExt = extSearchEnabled_;
    std::thread([this, q, useYt, useExt] {
        std::string err;
        std::vector<ExtTrack> tracks;
        if (useYt) {
            std::string ytErr;
            auto yt = extHost_.searchYouTubeMusicDirect(q, &ytErr);
            tracks.insert(tracks.end(), yt.begin(), yt.end());
            if (!ytErr.empty()) err = ytErr;
        }
        if (useExt) {
            std::string extErr;
            auto sub = extHost_.searchAll(q, &extErr);
            tracks.insert(tracks.end(), sub.begin(), sub.end());
            if (!extErr.empty()) err = extErr;
        }
        QMetaObject::invokeMethod(this, [this, tracks, err] {
            extBusy_ = false;
            extSearchResults_ = tracks;
            extStatus_ = tracks.empty()
                ? (err.empty() ? QStringLiteral("Không tìm thấy kết quả") : fromUtf8(err))
                : QString("Tìm thấy %1 bài").arg(tracks.size());
            update();
        }, Qt::QueuedConnection);
    }).detach();
}

void PlayerWidget::playExtTrack(int idx) {
    if (extBusy_ || idx < 0 || idx >= int(extSearchResults_.size())) return;
    const ExtTrack tr = extSearchResults_[size_t(idx)];
    extBusy_ = true;
    extStatus_ = QStringLiteral("Đang lấy link phát: ") + fromUtf8(tr.title);
    update();
    std::thread([this, tr] {
        ExtDownloadResult dl = extHost_.resolveDownload(tr.sourceExtId, tr);
        QMetaObject::invokeMethod(this, [this, tr, dl] {
            extBusy_ = false;
            if (!dl.ok || dl.url.empty()) {
                extStatus_ = dl.error.empty() ? QStringLiteral("Không lấy được link phát") : fromUtf8(dl.error);
                update();
                return;
            }
            Track item;
            item.path = fromUtf8(dl.url);
            item.title = fromUtf8(tr.title);
            item.artist = fromUtf8(tr.artist);
            item.duration = tr.durationSec;
            item.probed = true;
            playlist_.append(item);
            loadIndex(playlist_.size() - 1, true);
            extStatus_ = QStringLiteral("Đang phát: ") + item.title;
            update();
        }, Qt::QueuedConnection);
    }).detach();
}

void PlayerWidget::drawExtensions(QPainter& p) {
    const QRectF in = panelInner();
    p.setPen(QColor(255, 255, 255, 240));
    p.setFont(uiFont(20, true));
    p.drawText(QRectF(in.left(), in.top(), in.width() - 44, 32), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Tìm kiếm & Tiện ích"));

    // Dấu "+" bo tròn đặt ở trên cùng để thêm extension (.spotiflac-ext / GitHub)
    extAddRect_ = QRectF(in.right() - 32, in.top(), 32, 32);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(52, 199, 89, 230));
    p.drawEllipse(extAddRect_);
    p.setPen(Qt::white);
    p.setFont(uiFont(20, true));
    p.drawText(extAddRect_, Qt::AlignCenter, QStringLiteral("+"));

    extImportFileRect_ = QRectF();
    extImportRepoRect_ = QRectF();

    extSearchBoxRect_ = QRectF(in.left(), in.top() + 44, in.width(), 34);
    p.setPen(QPen(QColor(255, 255, 255, 45), 1));
    p.setBrush(QColor(255, 255, 255, 24));
    p.drawRoundedRect(extSearchBoxRect_, 12, 12);
    p.setPen(QColor(255, 255, 255, extSearchQuery_.isEmpty() ? 130 : 235));
    p.setFont(uiFont(13));
    p.drawText(extSearchBoxRect_.adjusted(12, 0, -12, 0), Qt::AlignLeft | Qt::AlignVCenter,
               extSearchQuery_.isEmpty() ? QStringLiteral("🔍 Nhấn để tìm bài hát trực tuyến...") : extSearchQuery_);

    extYtChipRect_ = QRectF(in.left(), in.top() + 84, 128, 24);
    extExtChipRect_ = QRectF(in.left() + 136, in.top() + 84, 108, 24);
    p.setPen(Qt::NoPen);
    p.setBrush(ytDirectEnabled_ ? accentColor() : QColor(255, 255, 255, 45));
    p.drawRoundedRect(extYtChipRect_, 12, 12);
    p.setBrush(extSearchEnabled_ ? accentColor() : QColor(255, 255, 255, 45));
    p.drawRoundedRect(extExtChipRect_, 12, 12);
    p.setPen(Qt::white);
    p.setFont(uiFont(11, true));
    p.drawText(extYtChipRect_, Qt::AlignCenter, QStringLiteral("YouTube Music"));
    p.drawText(extExtChipRect_, Qt::AlignCenter, QStringLiteral("Extension"));

    if (!extStatus_.isEmpty()) {
        p.setPen(QColor(180, 235, 255, 210));
        p.setFont(uiFont(11, true));
        p.drawText(QRectF(in.left(), in.top() + 114, in.width(), 18), Qt::AlignLeft | Qt::AlignVCenter, extStatus_);
    }

    const double listY = in.top() + 136.0;
    p.save();
    p.setClipRect(QRectF(in.left(), listY, in.width(), in.bottom() - listY));
    double curY = listY - extScroll_;

    if (extensions_.empty()) {
        p.setPen(QColor(255, 255, 255, 125));
        p.setFont(uiFont(13));
        p.drawText(QRectF(in.left(), listY + 16, in.width(), 90), Qt::AlignCenter | Qt::TextWordWrap,
                   QStringLiteral("Chưa có extension nào\nHỗ trợ gói .spotiflac-ext (manifest.json + index.js + icon.png) hoặc GitHub repo"));
    }

    for (size_t i = 0; i < extensions_.size(); ++i) {
        const auto& e = extensions_[i];
        const QRectF row(in.left(), curY, in.width(), 50.0);
        if (row.bottom() >= listY && row.top() <= in.bottom()) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, 22));
            p.drawRoundedRect(row, 10, 10);
            p.setPen(QColor(255, 255, 255, 235));
            p.setFont(uiFont(14, true));
            p.drawText(QRectF(row.left() + 12, row.top() + 6, row.width() - 106, 20), Qt::AlignLeft | Qt::AlignVCenter,
                       fromUtf8(e.displayName) + QString(" v%1").arg(fromUtf8(e.version)));
            p.setPen(QColor(255, 255, 255, 130));
            p.setFont(uiFont(11));
            p.drawText(QRectF(row.left() + 12, row.top() + 26, row.width() - 106, 18), Qt::AlignLeft | Qt::AlignVCenter,
                       fromUtf8(e.description.empty() ? e.author : e.description));

            const QRectF swR(row.right() - 86, row.center().y() - 13, 44, 26);
            p.setPen(Qt::NoPen);
            p.setBrush(e.enabled ? QColor(52, 199, 89) : QColor(255, 255, 255, 65));
            p.drawRoundedRect(swR, 13, 13);
            p.setBrush(Qt::white);
            p.drawEllipse(QPointF(e.enabled ? swR.right() - 13 : swR.left() + 13, swR.center().y()), 10, 10);

            const QRectF delR(row.right() - 34, row.center().y() - 13, 28, 26);
            p.setBrush(QColor(255, 80, 80, 80));
            p.drawRoundedRect(delR, 8, 8);
            p.setPen(Qt::white);
            p.setFont(uiFont(12, true));
            p.drawText(delR, Qt::AlignCenter, QStringLiteral("✕"));
        }
        curY += 56.0;
    }

    if (!extSearchResults_.empty()) {
        p.setPen(QColor(255, 255, 255, 200));
        p.setFont(uiFont(13, true));
        p.drawText(QRectF(in.left(), curY + 4, in.width(), 22), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("Kết quả tìm kiếm (nhấn để phát)"));
        curY += 32.0;
        for (size_t i = 0; i < extSearchResults_.size(); ++i) {
            const auto& t = extSearchResults_[i];
            const QRectF row(in.left(), curY, in.width(), 52.0);
            if (row.bottom() >= listY && row.top() <= in.bottom()) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 255, 255, 28));
                p.drawRoundedRect(row, 10, 10);
                p.setPen(QColor(255, 255, 255, 240));
                p.setFont(uiFont(14, true));
                p.drawText(QRectF(row.left() + 12, row.top() + 6, row.width() - 24, 20),
                           Qt::AlignLeft | Qt::AlignVCenter, fromUtf8(t.title));
                p.setPen(QColor(255, 255, 255, 135));
                p.setFont(uiFont(12));
                p.drawText(QRectF(row.left() + 12, row.top() + 27, row.width() - 24, 18),
                           Qt::AlignLeft | Qt::AlignVCenter, fromUtf8(t.artist));
            }
            curY += 56.0;
        }
    }
    p.restore();
}

// ------------------------------- Media Windows (SMTC / phím media) -------------------------------

void PlayerWidget::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    displayOff_ = false;
    updateFrameTimer();
#ifdef Q_OS_WIN
    {
        const HWND hwnd = reinterpret_cast<HWND>(winId());
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        COLORREF caption = 0x000A0808;
        COLORREF text = 0x00FFFFFF;
        COLORREF border = 0x001E1A1A;
        DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
        DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &text, sizeof(text));
        DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
    }
    if (!powerNotifyInit_) {
        powerNotifyInit_ = true;
        registerPowerNotifications();
    }
#endif
    if (mediaInit_) return;
    mediaInit_ = true;

    MediaCallbacks cb;
    cb.play = [this] {
        QMetaObject::invokeMethod(this, [this] { if (!playlist_.isEmpty() && !player_.playing()) togglePlay(); }, Qt::QueuedConnection);
    };
    cb.pause = [this] {
        QMetaObject::invokeMethod(this, [this] { if (player_.playing()) togglePlay(); }, Qt::QueuedConnection);
    };
    cb.next = [this] {
        QMetaObject::invokeMethod(this, [this] { next(false); }, Qt::QueuedConnection);
    };
    cb.prev = [this] {
        QMetaObject::invokeMethod(this, [this] { prev(); }, Qt::QueuedConnection);
    };
    media_.init(reinterpret_cast<void*>(winId()), cb);
    if (!media_.available()) registerHotkeys();
    lastMediaKey_.clear();
    lastMediaState_ = -1;
    updateMedia();
}

void PlayerWidget::updateMedia() {
    if (!mediaInit_ || !media_.available()) return;
    const QString key = title_ + QChar(0x1f) + artist_;
    if (key != lastMediaKey_) {
        lastMediaKey_ = key;
        media_.setMetadata(title_.toUtf8().toStdString(), artist_.toUtf8().toStdString());
    }
    const int st = playlist_.isEmpty() ? 0 : (player_.playing() ? 2 : 1);
    if (st != lastMediaState_) {
        lastMediaState_ = st;
        media_.setPlaybackState(st);
    }
}

void PlayerWidget::registerHotkeys() {
#ifdef Q_OS_WIN
    const HWND h = reinterpret_cast<HWND>(winId());
    bool any = false;
    any = RegisterHotKey(h, 1, MOD_NOREPEAT, VK_MEDIA_PLAY_PAUSE) || any;
    any = RegisterHotKey(h, 2, MOD_NOREPEAT, VK_MEDIA_NEXT_TRACK) || any;
    any = RegisterHotKey(h, 3, MOD_NOREPEAT, VK_MEDIA_PREV_TRACK) || any;
    any = RegisterHotKey(h, 4, MOD_NOREPEAT, VK_MEDIA_STOP) || any;
    hotkeysOn_ = any;
#endif
}

void PlayerWidget::unregisterHotkeys() {
#ifdef Q_OS_WIN
    if (!hotkeysOn_) return;
    const HWND h = reinterpret_cast<HWND>(winId());
    for (int id = 1; id <= 4; ++id) UnregisterHotKey(h, id);
    hotkeysOn_ = false;
#endif
}

bool PlayerWidget::nativeEvent(const QByteArray& type, void* message, qintptr* result) {
#ifdef Q_OS_WIN
    if (type == "windows_generic_MSG") {
        const MSG* m = static_cast<const MSG*>(message);
        if (hotkeysOn_ && m->message == WM_HOTKEY) {
            switch (int(m->wParam)) {
            case 1: if (!playlist_.isEmpty()) togglePlay(); break;
            case 2: next(false); break;
            case 3: prev(); break;
            case 4: player_.pause(); setPowerKeepAwake(false); break;
            default: break;
            }
            if (result) *result = 0;
            return true;
        }
        if (m->message == WM_POWERBROADCAST) {
            constexpr UINT_PTR kPbtResumeAuto = 0x0012;
            constexpr UINT_PTR kPbtResumeSusp = 0x0007;
            constexpr UINT_PTR kPbtPowerSetting = 0x8013;
            if (m->wParam == kPbtPowerSetting && m->lParam != 0) {
                const auto* ps = reinterpret_cast<const FMusicPowerBroadcastSetting*>(m->lParam);
                if (ps->DataLength >= sizeof(DWORD)) {
                    DWORD val = 0;
                    std::memcpy(&val, ps->Data, sizeof(DWORD));
                    if (std::memcmp(&ps->PowerSetting, &kGuidConsoleDisplayState, sizeof(GUID)) == 0 ||
                        std::memcmp(&ps->PowerSetting, &kGuidMonitorPowerOn, sizeof(GUID)) == 0) {
                        displayOff_ = (val == 0);
                        updateFrameTimer();
                        if (val != 0) scheduleAudioCheck();
                    }
                }
            } else if (m->wParam == kPbtResumeAuto || m->wParam == kPbtResumeSusp) {
                displayOff_ = false;
                updateFrameTimer();
                scheduleAudioCheck();
            }
        }
    }
#endif
    return QWidget::nativeEvent(type, message, result);
}

void PlayerWidget::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    updateFrameTimer();
}

void PlayerWidget::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange) {
        updateFrameTimer();
    } else if (e->type() == QEvent::ActivationChange && isActiveWindow() && displayOff_) {
        displayOff_ = false;
        updateFrameTimer();
    }
}
