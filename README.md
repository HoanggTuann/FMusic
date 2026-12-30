# FMusic — Apple Music-Style Audio Player (v1.5.0)

A high-performance, cross-platform audio player leveraging a shared C++17 core for decoding (**FFmpeg** & **BASS Audio Library** editions) and real-time DSP, coupled with native GUI frontends for **Windows (Qt6)**, **iOS (SwiftUI)**, and **Android (Jetpack Compose + JNI)**.

---

## 🌟 Changelog by Version

### v1.5.0
- **Mornye-Inspired Cover Palette**: Automatically extracts the dominant vibrant color from the current track's cover art across Windows, Android, and iOS to tint the dock, buttons, progress bar, and cards (toggleable in Settings).
- **Mornye-Style EQ Curve**: Added a real-time smooth Bezier frequency response curve above the 10-band / 20-band EQ sliders on all 3 platforms.
- **YouTube Music Auth Fix**: Added `SAPISIDHASH` authorization header generation, `Origin`/`Referer` headers, and mobile Safari/Chrome WebView User-Agents so in-app YouTube Music verification works reliably.

### v1.4.2
- **System Notification Sync**: Full playback state & metadata synchronization with iOS Control Center / Lock Screen (`MPNowPlayingInfoCenter`), Android `Notification.MediaStyle` + `MediaSession`, and Windows SMTC.
- **Audio Analyzer Suite (`...` button)**: Added a `...` menu button next to the track title (above the progress bar) on Windows, Android, and iOS featuring:
  - **Spectrum Analyzer**: Fixed EQ-style frequency bands (10 / 20 bands, 20 Hz – 20 kHz / 48 kHz).
  - **Spectrogram**: Real-time color-mapped waterfall from 20 Hz to 20 kHz (up to 48 kHz at 96 kHz sample rate).
  - **Scope**: Real-time waveform oscilloscope.
- **UI & Dock Polish**:
  - Windows: Refined iOS-inspired rounded UI, floating rounded dock, and collapsible dock toggled by the rounded-square `FM` icon button.
  - Vivid/darker dock icons across Windows, Android, and iOS, plus improved Light Mode button contrast on iOS.

### v1.4.0
- **Light / Dark Mode & 10 Accent Palettes**: Cross-platform Light/Dark theme toggle (with Win32 DWM titlebar sync on Windows) and 10 accent color palettes applied to dock, buttons, progress bar, and option cards.
- **Exact-Second Resume on Launch**: Saves the active track, exact playback position (in seconds), and play/pause state on exit/background and resumes seamlessly on reopen.
- **Direct YouTube Music & Bot Verification**: Built-in free YouTube Music search & highest-kbps audio streaming with local stream caching, plus in-app YouTube Music verification (WebView on iOS/Android, Cookie support on Windows) and independent toggles for YouTube Music / Extension search.
- **Non-Repeating Shuffle**: Cycle-based shuffle anchored on the current track so songs never repeat until the full cycle finishes.
- **Accurate Format Detection & Dedicated BASS Installer**: Displays actual codec (`FLAC`, `ALAC`, `AAC`, `OPUS`, etc.) instead of `COREAUDIO`, and adds `FMusic-BASS-Setup-1.4.0.exe` / `Build Windows BASS Installer` workflow.

### v1.3.1
- **Extension Engine & Streaming Fixes**: Fixed QuickJS prelude syntax errors, added `.sflx` / `fetch()` / `file.download` support for SpotiFLAC-style extensions, and added local stream caching before playback.
- **Mobile UI & Lyrics**: Simplified mobile dock to 4 tabs (`Đang phát`, `Danh sách`, `Tìm kiếm`, `Cài đặt`), moved Sample Rate into EQ, moved Extensions (`Tiện ích`) with circular `+` into Settings, rounded iOS artwork without bass bounce, and expanded Unicode Unihan Kanji/Hanzi transliteration.

### v1.3
- **Independent Cover / Spectrum & Artwork Zoom**: Toggle cover art and radial spectrum independently, plus smooth zoom in/out on play/pause.
- **Non-Latin Lyric Transliteration**: Automatic Romaji/Pinyin/Romanization sub-line with bolder typography and `文A` toggle.
- **20-Band Equalizer & Extensions**: Added 20-band EQ mode and `.spotiflac-ext` / GitHub repository extension importer.
- **BASS Audio Library Edition**: Added parallel `FMusic-BASS` builds across Windows (`BASSWASAPI.dll`), Android, and iOS.

### v1.2
- **Windows Screen-Off Stability**: Prevented Windows EcoQoS/power throttling stutter when the display turns off while keeping audio playback smooth.
- **GitHub Actions Auto-Release**: Automated multi-platform builds and GitHub Release publishing.

### v1.1
- **Dynamic Sample Rate (44.1 / 48 / 96 kHz)**, **Android Compose + JNI support**, **Smart Playlists (`.fpl`)**, **HTTP/HTTPS Streaming**, **60 FPS Animations**, **iOS Background Playback**, **120x120 Ambient Blur**, and **EQ Presets (`.feq`)**.

---

## 🏗 System Architecture & Directory Structure

```
FMusic/
├── core/                           # Platform-Agnostic Core Logic (C++17)
│   ├── AudioDecoder.h/.cpp         # Demuxing, decoding (FFmpeg), dynamic sample rate, streaming
│   ├── CoverArt.h/.cpp             # Cover art decoding & scaling (libswscale)
│   ├── Equalizer.h/.cpp            # 10-band biquad peaking filters (RBJ) with dynamic SR
│   ├── EqPreset.h/.cpp             # FEQ format save/load parser
│   ├── FFT.h/.cpp                  # Radix-2 Fast Fourier Transform
│   ├── Lyrics.h/.cpp               # Synced LRC / unsynced lyrics parser
│   ├── Player.h/.cpp               # Playback engine, thread orchestration, DSP integration
│   ├── PlaylistFile.h/.cpp         # .fpl playlist load/save parser
│   ├── RingBuffer.h                # Interleaved PCM FIFO buffer
│   └── SpectrumAnalyzer.h/.cpp     # Hann window -> 4096-pt FFT -> 64 log bands (40 Hz–16 kHz)
├── windows/                        # Qt6 Frontend (QAudioSink / QPainter)
│   ├── CMakeLists.txt
│   ├── main.cpp
│   ├── PlayerWidget.h/.cpp
│   ├── MediaSession.h              # Windows SMTC / Global media keys
│   └── resources.qrc
├── ios/                            # iOS Frontend (SwiftUI / Metal / Core Image / AVAudioEngine)
│   ├── FMusicApp.swift
│   ├── Chrome.swift                # Liquid Glass tab bar, mini-player, settings
│   ├── NowPlayingViews.swift       # AmbientBackground, ArtworkStage, SpectrumRing, ProgressBar
│   ├── PanelViews.swift            # LyricsView, QueueView, EQView (.feq save/export)
│   ├── PlayerViewModel.swift       # AVAudioEngine pull-mode source node & background management
│   ├── MusicPlayerCore.h/.mm       # Obj-C++ bridge to C++ core
│   └── project.yml                 # XcodeGen configuration
├── android/                        # Android Frontend (Jetpack Compose / JNI / Kotlin)
│   ├── CMakeLists.txt
│   ├── app/
│   │   ├── build.gradle.kts
│   │   └── src/main/
│   │       ├── AndroidManifest.xml
│   │       ├── cpp/fmusic_jni.cpp  # JNI bindings to C++ core
│   │       └── java/com/fmusic/
│   │           ├── MainActivity.kt
│   │           ├── MusicPlayerCore.kt
│   │           ├── PlayerViewModel.kt
│   │           └── ui/             # Compose screens (NowPlaying, Lyrics, Queue, EQ, Settings)
├── scripts/build-ffmpeg-ios.sh     # FFmpeg iOS cross-compilation & XCFramework packager
└── tests/                          # Standalone DSP & Core test suite
    ├── test_core.cpp
    └── test_dsp.cpp
```

---

## 🛠 Platform Setup & Build Instructions

### 1. Windows Deployment (Visual Studio 2022 + CMake)
* **Prerequisites:** Visual Studio 2022 (C++ Desktop Workload), CMake ≥ 3.21, Qt 6.5+ (MSVC 64-bit + Qt Multimedia), vcpkg.

```cmd
:: Install dependencies via vcpkg
git clone https://github.com/microsoft/vcpkg C:\vcpkg && C:\vcpkg\bootstrap-vcpkg.bat
C:\vcpkg\vcpkg install ffmpeg:x64-windows

:: Build project
cd FMusic\windows
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake ^
  -DCMAKE_PREFIX_PATH=C:/Qt/6.7.2/msvc2019_64
cmake --build build --config Release

:: Deploy Qt runtime dependencies
C:\Qt\6.7.2\msvc2019_64\bin\windeployqt.exe build\Release\FMusic.exe
```
* **Hotkeys:**
  - `Space`: Play/Pause
  - `←` / `→`: Seek ±5s
  - `N` / `P`: Next / Previous track
  - `O`: Open local files
  - `U` / `Ctrl+U`: Open stream URL (localhost/HTTP)
  - `Ctrl+S`: Save playlist as `.fpl`
  - `L` / `Q` / `E`: Toggle Lyrics / Queue / EQ panel
  - `↑` / `↓`: Volume ±5%
  - Drag & Drop: `.mp3`, `.flac`, `.fpl`, `.feq` files

### 2. iOS Deployment (Xcode 15+ / iOS 16+)
1. **Compile Static FFmpeg Framework:** Run `./scripts/build-ffmpeg-ios.sh` on macOS to generate `ios/Frameworks/FFmpeg.xcframework`.
2. **Generate Xcode Project:** Run `cd ios && xcodegen generate`.
3. Open `FMusic.xcodeproj` in Xcode and run on device or simulator.

### 3. Android Deployment (Android Studio / Gradle)
1. Open the `android/` directory in Android Studio (Giraffe+ / Ladybug+).
2. Ensure Android NDK (r25+) and CMake (3.22+) are installed.
3. Build & Run: `./gradlew assembleFfmpegDebug` or `./gradlew assembleBassDebug` (or run directly on device).
