#pragma once
#include <QAudioDevice>
#include <QAudioSink>
#include <QByteArray>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QFuture>
#include <QHideEvent>
#include <QIODevice>
#include <QMediaDevices>
#include <QPixmap>
#include <QRectF>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include "ExtensionHost.h"
#include "Lyrics.h"
#include "MediaSession.h"
#include "Player.h"

// Thiết bị "pull": QAudioSink gọi readData() -> Player::pull() (luôn trả đủ dữ liệu, thiếu thì im lặng).
class PcmDevice : public QIODevice {
public:
    explicit PcmDevice(Player& p, QObject* parent = nullptr) : QIODevice(parent), p_(p) {}
    qint64 readData(char* data, qint64 maxlen) override {
        const qint64 frames = maxlen / qint64(2 * sizeof(float));
        p_.pull(reinterpret_cast<float*>(data), size_t(frames));
        return frames * qint64(2 * sizeof(float));
    }
    qint64 writeData(const char*, qint64) override { return -1; }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return qint64(1 << 20); }
private:
    Player& p_;
};

// Worker giữ QAudioSink + PcmDevice hoàn toàn trên audio thread riêng (MMCSS/TimeCritical), tách khỏi UI & DWM.
class AudioWorker : public QObject {
    Q_OBJECT
public:
    explicit AudioWorker(Player& p, QObject* parent = nullptr) : QObject(parent), p_(p) {}
    ~AudioWorker() override;

    int  initSink(const QAudioDevice& dev, int requestedRate, double volume);
    void initSinkAsync(const QAudioDevice& dev, int requestedRate, double volume);
    void ensureRunning(const QAudioDevice& dev, int requestedRate, double volume);
    void setVolume(double volume);
    void shutdown();

signals:
    void actualSampleRateChanged(int actualRate);
    void requestReinit();

private:
    void applyThreadBoost();
    void cleanupThreadBoost();
    void stopSink();

    Player& p_;
    QAudioSink* sink_ = nullptr;
    PcmDevice* pcm_ = nullptr;
    QByteArray deviceId_;
    double volume_ = 1.0;
    int lastRate_ = 0;
    bool threadBoosted_ = false;
    bool comInit_ = false;
    void* avrtHandle_ = nullptr;
    bool shuttingDown_ = false;
};

class PlayerWidget : public QWidget {
    Q_OBJECT
public:
    explicit PlayerWidget(QWidget* parent = nullptr);
    ~PlayerWidget() override;
    void openFiles(const QStringList& files);   // thay danh sách phát và phát bài đầu
    void addFiles(const QStringList& files);    // thêm vào cuối danh sách

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void changeEvent(QEvent*) override;
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;
    void closeEvent(QCloseEvent*) override;

private:
    struct Track { QString path, title, artist; double duration = 0.0; bool probed = false; };
    struct EqGeom { double left, top, h, colW; };
    // TASK 3: Nav order — 0=NowPlaying, 1=Lyrics, 2=Queue, 3=EQ, 4=Extensions, 5=Settings
    enum class Panel { None, Lyrics, Queue, Eq, Extensions, Settings, Analyzer };

    // --- phát nhạc / danh sách ---
    void loadIndex(int i, bool autoplay);
    void loadLyrics(const QString& path, const TrackInfo& ti);
    void setCover(const QImage& img);
    void next(bool automatic = false);
    void prev();
    void togglePlay();
    void openDialog(bool append);
    void openUrlDialog();
    void initAudioSink(bool sync = false);
    void scheduleAudioCheck();
    void updateFrameTimer();
    void setPowerKeepAwake(bool keep);
    void registerPowerNotifications();
    void unregisterPowerNotifications();
    void removeTrack(int i);
    void clearPlaylist();
    void addTracks(const QStringList& files);
    void onTick();
    void updateDrag(double x);

    // TASK 4: Playlist save/load — .fpl format
    void savePlaylist();
    void loadPlaylist(const QString& path);

    // --- panel ---
    void togglePanel(Panel p);
    void handlePanelPress(const QPointF& pt, Qt::MouseButton b);
    QRectF panelInner() const;
    double listTop() const;
    int    rowAt(const QPointF& pt) const;
    QRectF queueAddRect() const;
    QRectF queueClearRect() const;
    QRectF queueSearchRect() const;
    QVector<int> filteredQueueIndices() const;
    QRectF presetRect(int i) const;
    QRectF eqToggleRect() const;
    EqGeom eqGeom() const;
    void   setEqFromY(int band, double y);
    void   loadEq();
    void   saveEq();
    void   layoutLyrics(double width);
    void   loadSettings(bool restoreQueue = true);
    void   saveSettings();
    QRectF settingsRow(int i) const;
    void   setSettingFromX(int row, double x);
    void   applyVolume();
    void   updateMedia();
    void   registerHotkeys();
    void   unregisterHotkeys();

    // TASK 5: EQ preset save/load
    void saveEqPreset();
    void loadEqPreset(const QString& path);

    // --- vẽ ---
    void computeLayout();
    void ensureShadow();
    void drawBackdrop(QPainter& p, const QPixmap& pix, double t, double opacity);
    void drawBackground(QPainter& p, double t);
    void drawArtAndSpectrum(QPainter& p, const float* bands);
    void drawTexts(QPainter& p);
    void drawProgress(QPainter& p);
    void drawControls(QPainter& p);
    void drawSidebar(QPainter& p);
    void drawSettings(QPainter& p);
    void drawPanel(QPainter& p);
    void drawLyrics(QPainter& p);
    void drawQueue(QPainter& p);
    void drawEq(QPainter& p);
    void drawExtensions(QPainter& p);
    void drawAnalyzer(QPainter& p);

    void initExtensions();
    void refreshExtensions();
    void importExtArchive();
    void importExtFromGitHub();
    void searchWithExtensions();
    void playExtTrack(int idx);

    Player player_;
    MediaSession media_;
    bool mediaInit_ = false, hotkeysOn_ = false;
    QString lastMediaKey_;
    int lastMediaState_ = -1;
    QMediaDevices* mediaDevices_ = nullptr;
    QThread* audioThread_ = nullptr;
    AudioWorker* audioWorker_ = nullptr;
    QTimer tick_, frame_, audioRecoverTimer_;
    QElapsedTimer clock_;
    qint64 lastMs_ = 0;
    double dt_ = 0.016;
    bool displayOff_ = false, powerKeepAwake_ = false, powerNotifyInit_ = false;
    void* displayNotify_ = nullptr;
    void* monitorNotify_ = nullptr;

    // danh sách phát
    QVector<Track> playlist_;
    int index_ = -1, probeCursor_ = 0;
    bool shuffle_ = false;
    int repeat_ = 0;                   // 0 tắt, 1 lặp danh sách, 2 lặp 1 bài
    QVector<int> shuffleOrder_;
    int shuffleCursor_ = 0;
    void rebuildShuffleOrder(int anchor = -1);

    // TASK 4: đường dẫn playlist gần nhất
    QString lastPlaylistPath_;

    QString title_, artist_, formatBadge_;

    // hình ảnh
    QPixmap cover_, bg_, bgPrev_, shadowPix_;
    int shadowArt_ = 0, shadowPad_ = 0;
    float bgFade_ = 1.f, bassSmooth_ = 0.f, artScale_ = 0.86f, progThick_ = 5.f;

    // TASK 1: góc xoay nền ambient + ảnh nền đang chờ từ thread nền
    float bgAngle_ = 0.f;
    QFuture<QImage> bgPending_;
    bool bgPendingActive_ = false;

    // tương tác
    bool dragging_ = false, hoverProg_ = false;
    double dragPos_ = 0.0;
    int hoverRow_ = -1, eqDrag_ = -1, eqPreset_ = 0;

    // panel bên phải
    Panel panel_ = Panel::None, shownPanel_ = Panel::Lyrics;
    float panelAnim_ = 0.f;
    Lyrics lyrics_;
    QVector<double> lyricH_, lyricY_;
    int lyricLayoutW_ = -1;
    double lyricScroll_ = 0.0, lyricManual_ = 0.0, lyricTotalH_ = 0.0;
    bool lyricSnap_ = true;
    double queueScroll_ = 0.0;
    QString queueFilter_;

    // layout
    double mainX_ = 0.0, mainW_ = 0.0, titleY_ = 0.0;

    bool dockCollapsed_ = false;
    float dockAnim_ = 1.f;
    QRectF fmusicBtnRect_, analyzerBtnRect_;
    int analyzerMode_ = 0;      // 0=Spectrum, 1=Spectrogram, 2=Scope
    int analyzerBandCount_ = 20;
    float analyzerMaxFreq_ = 20000.f;
    QVector<QVector<float>> spectroHistory_;
    QRectF analyzerTabRects_[3], analyzerBandRect_, analyzerFreqRect_;

    // cài đặt
    bool setAmbient_ = true, setShowCover_ = true, setSpectrum_ = true, setCoverZoom_ = true, setShowTranslit_ = true;
    bool lightMode_ = false, autoCoverColor_ = true, resumeOnLaunch_ = true, extSearchEnabled_ = true, ytDirectEnabled_ = true;
    int accentPalette_ = 0;
    QColor coverAccent_;
    double setLyricOffsetMs_ = 0.0, volume_ = 1.0;
    int setDrag_ = -1;
    QRectF paletteRects_[10];
    QRectF extYtChipRect_, extExtChipRect_;
    QColor accentColor() const;
    void applyWindowTheme();

    // TASK 6: Tần số lấy mẫu
    int sampleRate_ = 44100;

    QRectF artRect_, progRect_, prevRect_, playRect_, nextRect_, openRect_, shufRect_, repRect_, panelRect_;
    QRectF navRects_[6];
    QRectF lyricTranslitRect_;

    // TASK 5: EQ preset user-defined & 10/20 bands
    int eqBandCount_ = Equalizer::kBands;
    QRectF eqModeRects_[2];
    QVector<QString> userPresetNames_;
    QVector<QString> userPresetPaths_;
    QRectF eqSaveRect_;
    QRectF eqExportRect_;

    // TASK 6: vị trí các nút sample rate
    QRectF srRects_[3];     // 44100 | 48000 | 96000

    // Extensions (.spotiflac-ext / GitHub)
    ExtensionHost extHost_;
    std::vector<ExtensionInfo> extensions_;
    std::vector<ExtTrack> extSearchResults_;
    QString extSearchQuery_, extStatus_;
    bool extBusy_ = false;
    double extScroll_ = 0.0;
    QRectF extAddRect_, extImportFileRect_, extImportRepoRect_, extSearchBoxRect_;
};
