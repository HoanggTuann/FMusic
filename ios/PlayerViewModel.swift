import SwiftUI
import AVFoundation
import MediaPlayer
import CoreImage
import CoreImage.CIFilterBuiltins

/// Model riêng cho spectrum: chỉ view vẽ sóng nhạc quan sát nó nên 60 fps không làm render lại cả màn hình.
final class SpectrumModel: ObservableObject {
    @Published var bands = [Float](repeating: 0, count: 64)
    @Published var bass: Float = 0
    @Published var fixedBands = [Float](repeating: 0, count: 20)
    @Published var scope = [Float](repeating: 0, count: 192)
    @Published var spectrogram: [[Float]] = []
}

/// Nền ambient: thu nhỏ ảnh bìa, Gaussian blur bằng Core Image (chạy trên GPU/Metal), tăng bão hoà, hạ sáng.
enum Backdrop {
    private static let context = CIContext()   // Metal-backed mặc định

    static func make(from image: UIImage) -> UIImage? {
        guard let cg = image.cgImage else { return nil }
        var ci = CIImage(cgImage: cg)
        let scale = 128 / max(ci.extent.width, ci.extent.height)
        ci = ci.transformed(by: CGAffineTransform(scaleX: scale, y: scale))
        let rect = ci.extent

        let blur = CIFilter.gaussianBlur()
        blur.inputImage = ci.clampedToExtent()
        blur.radius = 10
        guard var out = blur.outputImage else { return nil }

        let color = CIFilter.colorControls()
        color.inputImage = out
        color.saturation = 1.5
        color.brightness = -0.12
        color.contrast = 1.05
        out = color.outputImage ?? out

        guard let result = context.createCGImage(out, from: rect) else { return nil }
        return UIImage(cgImage: result)
    }
}

struct TrackItem: Identifiable, Equatable {
    let id = UUID()
    let url: URL
    var title: String
    var artist: String = ""
    var duration: Double = 0
}

struct LyricLine: Identifiable {
    let id: Int
    let time: Double      // -1 nếu lời không có mốc thời gian
    let text: String
    let translit: String
}

enum RepeatMode: Int { case off = 0, all = 1, one = 2 }

final class PlayerViewModel: NSObject, ObservableObject {
    let spectrum = SpectrumModel()

    @Published var title = "Chưa có bài hát"
    // TASK 1 & 5: Cập nhật văn bản placeholder
    @Published var artist = "Mở Danh sách phát để thêm nhạc"
    @Published var cover: UIImage?
    @Published var backdrop: UIImage?
    @Published var coverToken = 0
    @Published var isPlaying = false
    @Published var position: Double = 0
    @Published var duration: Double = 0
    @Published var audioFormatBadge = ""

    // danh sách phát
    @Published var tracks: [TrackItem] = []
    @Published var currentIndex = -1
    @Published var shuffle = false
    @Published var repeatMode: RepeatMode = .off

    // lời bài hát
    @Published var lyrics: [LyricLine] = []
    @Published var lyricsSynced = false
    @Published var currentLyric = -1

    // equalizer
    let backendName = MusicPlayerCore.backendName()
    @Published var eqEnabled = false
    @Published var eqBandCount = 10
    @Published var eqGains = [Float](repeating: 0, count: 10)
    @Published var eqPreset = 0          // -1 = tuỳ chỉnh

    // TASK 3: User preset management
    @Published var userPresets: [(name: String, gains: [Float])] = []

    // Extensions (.spotiflac-ext / GitHub)
    @Published var extensions: [MPCExtensionInfo] = []
    @Published var extSearchResults: [MPCExtTrack] = []
    @Published var extBusy = false
    @Published var extStatus = ""

    // TASK 2: Dynamic sample rate
    @Published var sampleRate: Int = 44100
    @Published var analyzerOpen: Bool = false
    @Published var analyzerMaxFreq: Float = 20000
    @Published var analyzerBandCount: Int = 20

    // Giao diện Sáng/Tối, Phối màu, Phát tiếp khi mở lại & Tìm kiếm trực tuyến
    @Published var lightMode: Bool = false
    @Published var accentPalette: Int = 0
    @Published var autoCoverColor: Bool = true
    @Published var coverAccent: Color? = nil
    @Published var resumeOnLaunch: Bool = true
    @Published var extSearchEnabled: Bool = true
    @Published var ytMusicDirectEnabled: Bool = true
    @Published var hasYouTubeAuth: Bool = false

    static let paletteColors: [Color] = [
        Color(red: 0.20, green: 0.78, blue: 0.35), // Emerald
        Color(red: 0.04, green: 0.52, blue: 1.00), // Ocean
        Color(red: 0.20, green: 0.68, blue: 0.90), // Cyan
        Color(red: 0.37, green: 0.36, blue: 0.90), // Indigo
        Color(red: 0.69, green: 0.32, blue: 0.87), // Violet
        Color(red: 1.00, green: 0.22, blue: 0.37), // Rose
        Color(red: 1.00, green: 0.27, blue: 0.23), // Crimson
        Color(red: 1.00, green: 0.42, blue: 0.29), // Coral
        Color(red: 1.00, green: 0.62, blue: 0.04), // Sunset
        Color(red: 0.00, green: 0.78, blue: 0.75)  // Mint
    ]
    static let paletteNames: [String] = ["Ngọc", "Dương", "Lam", "Chàm", "Tím", "Hồng", "Đỏ", "San hô", "Cam", "Bạc hà"]
    var accentColor: Color {
        if autoCoverColor, let c = coverAccent { return c }
        let idx = (accentPalette >= 0 && accentPalette < Self.paletteColors.count) ? accentPalette : 0
        return Self.paletteColors[idx]
    }

    private let core = MusicPlayerCore()
    private let engine = AVAudioEngine()
    private var sourceNode: AVAudioSourceNode!
    private var scopedURL: URL?
    private var lrcByName: [String: URL] = [:]
    private var link: CADisplayLink?
    private var backgroundTimer: DispatchSourceTimer?
    private var bandBuffer = [Float](repeating: 0, count: 64)
    private var fixedBuffer = [Float](repeating: 0, count: 20)
    private var scopeBuffer = [Float](repeating: 0, count: 192)
    private var spectroBuffer = [Float](repeating: 0, count: 48)
    private var hasHandledEnd = false
    private var lastSavedTickSec: Double = -10
    private var lastNowPlayingSyncSec: Double = -10
    private var didAttemptResume = false
    private var shuffleOrder: [Int] = []
    private var shuffleCursor: Int = 0

    override init() {
        super.init()
        // TASK 2: load persisted sample rate
        let storedSR = UserDefaults.standard.integer(forKey: "sampleRate")
        if storedSR > 0 { 
            sampleRate = storedSR
            core.setSampleRate(storedSR)
        }
        // Load persisted shuffle, repeat mode, theme & resume settings
        let d = UserDefaults.standard
        shuffle = d.bool(forKey: "shuffle")
        let repVal = d.integer(forKey: "repeatMode")
        repeatMode = RepeatMode(rawValue: repVal) ?? .off
        lightMode = d.bool(forKey: "ui.lightMode")
        accentPalette = d.integer(forKey: "ui.accentPalette")
        autoCoverColor = d.object(forKey: "ui.autoCoverColor") as? Bool ?? true
        resumeOnLaunch = d.object(forKey: "playback.resumeOnLaunch") as? Bool ?? true
        extSearchEnabled = d.object(forKey: "ext.searchEnabled") as? Bool ?? true
        ytMusicDirectEnabled = d.object(forKey: "ext.ytDirectEnabled") as? Bool ?? true
        hasYouTubeAuth = !MusicPlayerCore.extYouTubeCookie().isEmpty

        loadEq()
        // TASK 3: load user presets on startup
        loadUserPresets()
        initExtensions()
        configureAudio()
        configureRemoteCommands()
        startBackgroundMonitoring()
        NotificationCenter.default.addObserver(self, selector: #selector(handleAppBackground),
            name: UIApplication.didEnterBackgroundNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(handleAppBackground),
            name: UIApplication.willResignActiveNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(handleAppBackground),
            name: UIApplication.willTerminateNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(handleAppActive),
            name: UIApplication.didBecomeActiveNotification, object: nil)
        link = CADisplayLink(target: self, selector: #selector(tick))
        link?.add(to: .main, forMode: .common)
    }

    deinit {
        backgroundTimer?.cancel()
        link?.invalidate()
        engine.stop()
        scopedURL?.stopAccessingSecurityScopedResource()
        NotificationCenter.default.removeObserver(self)
    }

    // MARK: Audio engine
    // TASK 1: Background playback + interruption/route-change handling
    // TASK 2: Uses dynamic sampleRate instead of hardcoded 44100
    private func configureAudio() {
        let session = AVAudioSession.sharedInstance()
        try? session.setCategory(.playback, mode: .default, options: [.allowBluetooth, .allowAirPlay])
        try? session.setPreferredSampleRate(Double(sampleRate))
        try? session.setActive(true, options: .notifyOthersOnDeactivation)

        // Handle interruptions (phone calls, Siri, etc.)
        NotificationCenter.default.addObserver(self, selector: #selector(handleInterruption),
            name: AVAudioSession.interruptionNotification, object: session)
        // Handle route changes (headphones unplugged, etc.)
        NotificationCenter.default.addObserver(self, selector: #selector(handleRouteChange),
            name: AVAudioSession.routeChangeNotification, object: session)

        // Đồng bộ sample rate với phần cứng thực tế để tránh tăng/giảm tốc độ nhạc
        let hwRate = session.sampleRate > 0 ? Int(session.sampleRate) : sampleRate
        let effectiveSR = (sampleRate == 96000 && hwRate >= 96000) ? 96000 : (hwRate > 0 ? hwRate : sampleRate)
        core.setSampleRate(effectiveSR)

        let format = AVAudioFormat(standardFormatWithSampleRate: Double(effectiveSR), channels: 2)!   // float32 planar
        let core = self.core
        sourceNode = AVAudioSourceNode(format: format) { [weak self] _, _, frameCount, abl -> OSStatus in
            let list = UnsafeMutableAudioBufferListPointer(abl)
            guard list.count >= 2, let l = list[0].mData, let r = list[1].mData else { return noErr }
            core.pullLeft(l.assumingMemoryBound(to: Float.self),
                          right: r.assumingMemoryBound(to: Float.self),
                          frames: Int(frameCount))
            if core.ended {
                self?.handlePlaybackEnded()
            }
            return noErr
        }
        engine.attach(sourceNode)
        engine.connect(sourceNode, to: engine.mainMixerNode, format: format)
        try? engine.start()
    }

    // TASK 1: Xử lý ngắt (gọi điện, Siri, v.v.)
    @objc private func handleInterruption(_ n: Notification) {
        guard let info = n.userInfo,
              let typeVal = info[AVAudioSessionInterruptionTypeKey] as? UInt,
              let type = AVAudioSession.InterruptionType(rawValue: typeVal) else { return }
        if type == .began {
            pause()
        } else if type == .ended {
            if let opts = info[AVAudioSessionInterruptionOptionKey] as? UInt,
               AVAudioSession.InterruptionOptions(rawValue: opts).contains(.shouldResume) {
                play()
            }
        }
    }

    // TASK 1: Dừng khi rút tai nghe
    @objc private func handleRouteChange(_ n: Notification) {
        if let reason = n.userInfo?[AVAudioSessionRouteChangeReasonKey] as? UInt,
           reason == AVAudioSession.RouteChangeReason.oldDeviceUnavailable.rawValue {
            pause()
        }
    }

    // TASK 2: Set sample rate dynamically, reinitialise engine
    func setSampleRate(_ sr: Int) {
        sampleRate = sr
        UserDefaults.standard.set(sr, forKey: "sampleRate")
        engine.stop()
        // Detach old sourceNode before reconfiguring
        if let node = sourceNode { engine.detach(node) }
        configureAudio() // reinit with new SR and sets core.setSampleRate
    }

    // MARK: Background playback handling (khi tắt màn hình / khoá máy)
    private func startBackgroundMonitoring() {
        let timer = DispatchSource.makeTimerSource(queue: DispatchQueue.global(qos: .utility))
        timer.schedule(deadline: .now() + .milliseconds(500), repeating: .milliseconds(500))
        timer.setEventHandler { [weak self] in
            guard let self = self else { return }
            if self.isPlaying && self.core.ended {
                self.handlePlaybackEnded()
            }
        }
        timer.resume()
        backgroundTimer = timer
    }

    private func handlePlaybackEnded() {
        guard !hasHandledEnd, isPlaying else { return }
        hasHandledEnd = true
        DispatchQueue.main.async { [weak self] in
            guard let self = self, self.isPlaying else { return }
            self.next(automatic: true)
        }
    }

    // MARK: Danh sách phát
    /// Thay danh sách phát và phát bài đầu. Có thể kèm tệp .lrc (trùng tên với tệp nhạc) để có lời.
    func openFiles(_ urls: [URL]) { ingest(urls, append: false) }
    /// Thêm vào cuối danh sách.
    func addFiles(_ urls: [URL]) { ingest(urls, append: true) }

    /// Sao chép tệp được chọn vào vùng riêng của app (Documents/Imported) rồi phát từ bản sao.
    /// Nhờ vậy vẫn chạy khi chứng chỉ ký lại không cấp quyền đọc tệp bên ngoài sandbox.
    private func ingest(_ urls: [URL], append: Bool) {
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let local = urls.compactMap { Self.importToSandbox($0) }
            DispatchQueue.main.async {
                guard let self else { return }
                if local.isEmpty && !urls.isEmpty {
                    self.title = "Không nhập được tệp"
                    self.artist = "Hãy chép nhạc vào Tệp ▸ Trên iPhone ▸ FMusic"
                    return
                }
                self.finishIngest(local, append: append)
            }
        }
    }

    private static func documentsDir() -> URL? {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first
    }

    private static func importToSandbox(_ url: URL) -> URL? {
        let fm = FileManager.default
        guard let docs = documentsDir() else { return nil }
        if url.standardizedFileURL.path.hasPrefix(docs.standardizedFileURL.path) { return url }   // đã nằm trong sandbox
        let dir = docs.appendingPathComponent("Imported", isDirectory: true)
        try? fm.createDirectory(at: dir, withIntermediateDirectories: true)
        let dest = dir.appendingPathComponent(url.lastPathComponent)

        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }

        let srcSize = (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? -1
        let dstSize = (try? dest.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? -2
        if fm.fileExists(atPath: dest.path), srcSize == dstSize { return dest }                  // đã có bản sao
        try? fm.removeItem(at: dest)
        do {
            try fm.copyItem(at: url, to: dest)
            return dest
        } catch {
            if let data = try? Data(contentsOf: url), (try? data.write(to: dest)) != nil { return dest }
            return nil
        }
    }

    /// Quét thư mục Documents của app (Tệp ▸ Trên iPhone ▸ FMusic): thêm nhạc/.lrc mà người dùng chép vào bằng app Tệp.
    func scanDocuments() {
        let fm = FileManager.default
        guard let docs = Self.documentsDir() else { return }
        try? fm.createDirectory(at: docs.appendingPathComponent("Imported", isDirectory: true), withIntermediateDirectories: true)
        let exts: Set<String> = ["mp3", "flac", "m4a", "aac", "wav", "ogg", "opus", "wma", "ape", "aiff", "wv"]
        var found: [URL] = []
        if let en = fm.enumerator(at: docs, includingPropertiesForKeys: nil, options: [.skipsHiddenFiles]) {
            for case let u as URL in en {
                if u.path.contains("/Extensions/") || u.path.contains("/EQPresets/") { continue }
                let e = u.pathExtension.lowercased()
                if exts.contains(e) { found.append(u) }
                else if e == "lrc" { lrcByName[u.deletingPathExtension().lastPathComponent.lowercased()] = u }
            }
        }
        let known = Set(tracks.map { $0.url.standardizedFileURL.path })
        let fresh = found.filter { !known.contains($0.standardizedFileURL.path) }
                         .sorted { $0.lastPathComponent < $1.lastPathComponent }
        if !fresh.isEmpty {
            let items = fresh.map { TrackItem(url: $0, title: $0.deletingPathExtension().lastPathComponent) }
            tracks.append(contentsOf: items)
            probe(items)
        }
        if currentIndex < 0 && !tracks.isEmpty {
            restoreLastPlaybackIfNeeded()
        }
    }

    func setLightMode(_ v: Bool) {
        lightMode = v
        UserDefaults.standard.set(v, forKey: "ui.lightMode")
    }

    func setAccentPalette(_ v: Int) {
        accentPalette = v
        UserDefaults.standard.set(v, forKey: "ui.accentPalette")
    }

    func setAutoCoverColor(_ v: Bool) {
        autoCoverColor = v
        UserDefaults.standard.set(v, forKey: "ui.autoCoverColor")
    }

    static func extractVibrantColor(from image: UIImage) -> Color? {
        guard let cg = image.cgImage else { return nil }
        let w = 24, h = 24
        var buf = [UInt8](repeating: 0, count: w * h * 4)
        let cs = CGColorSpaceCreateDeviceRGB()
        guard let ctx = CGContext(data: &buf, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                  space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))
        var bestScore: Double = -1
        var bestR = 0.20, bestG = 0.78, bestB = 0.35
        for i in stride(from: 0, to: buf.count, by: 4) {
            let r = Double(buf[i]) / 255.0
            let g = Double(buf[i + 1]) / 255.0
            let b = Double(buf[i + 2]) / 255.0
            let mx = max(r, g, b), mn = min(r, g, b)
            let d = mx - mn
            let sat = mx > 0 ? d / mx : 0
            let lum = 0.299 * r + 0.587 * g + 0.114 * b
            if lum < 0.15 || lum > 0.88 { continue }
            let score = sat * 2.2 + (1.0 - abs(lum - 0.52))
            if score > bestScore {
                bestScore = score
                bestR = r; bestG = g; bestB = b
            }
        }
        return bestScore > 0 ? Color(red: bestR, green: bestG, blue: bestB) : nil
    }

    func setResumeOnLaunch(_ v: Bool) {
        resumeOnLaunch = v
        UserDefaults.standard.set(v, forKey: "playback.resumeOnLaunch")
    }

    func setExtSearchEnabled(_ v: Bool) {
        extSearchEnabled = v
        UserDefaults.standard.set(v, forKey: "ext.searchEnabled")
    }

    func setYtMusicDirectEnabled(_ v: Bool) {
        ytMusicDirectEnabled = v
        UserDefaults.standard.set(v, forKey: "ext.ytDirectEnabled")
    }

    func setYouTubeCookie(_ cookie: String) {
        let clean = cookie.trimmingCharacters(in: .whitespacesAndNewlines)
        MusicPlayerCore.extSetYouTubeCookie(clean)
        hasYouTubeAuth = !clean.isEmpty
    }

    @objc private func handleAppBackground() {
        savePlaybackState()
    }

    @objc private func handleAppActive() {
        updateNowPlaying()
    }

    func savePlaybackState() {
        let d = UserDefaults.standard
        if tracks.indices.contains(currentIndex) {
            d.set(tracks[currentIndex].url.path, forKey: "resume.trackPath")
            d.set(core.position, forKey: "resume.positionSec")
            d.set(isPlaying, forKey: "resume.wasPlaying")
        }
    }

    private func restoreLastPlaybackIfNeeded() {
        guard !didAttemptResume else { return }
        didAttemptResume = true
        let d = UserDefaults.standard
        if resumeOnLaunch, let savedPath = d.string(forKey: "resume.trackPath"),
           let idx = tracks.firstIndex(where: { $0.url.path == savedPath }) {
            let savedPos = d.double(forKey: "resume.positionSec")
            let shouldAuto = d.bool(forKey: "resume.wasPlaying")
            loadTrack(idx, autoplay: shouldAuto)
            if savedPos > 0.5 && savedPos < duration {
                seek(savedPos)
            }
            return
        }
        loadTrack(0, autoplay: false)
    }

    private func finishIngest(_ urls: [URL], append: Bool) {
        for u in urls where u.pathExtension.lowercased() == "lrc" {
            lrcByName[u.deletingPathExtension().lastPathComponent.lowercased()] = u
        }
        let audio = urls.filter { $0.pathExtension.lowercased() != "lrc" }
        guard !audio.isEmpty else {                                   // chỉ chọn .lrc -> nạp lại lời bài đang phát
            if tracks.indices.contains(currentIndex) { loadLyrics(for: tracks[currentIndex].url, embedded: core.trackInfo.lyrics) }
            return
        }
        if !append { tracks.removeAll(); currentIndex = -1 }
        let items = audio.map { TrackItem(url: $0, title: $0.deletingPathExtension().lastPathComponent) }
        tracks.append(contentsOf: items)
        probe(items)
        if currentIndex < 0 { loadTrack(0, autoplay: true) }
    }

    /// Đọc metadata nền (FFmpeg) cho từng bài để danh sách hiện đúng tên, nghệ sĩ, thời lượng.
    private func probe(_ items: [TrackItem]) {
        DispatchQueue.global(qos: .utility).async { [weak self] in
            for item in items {
                let ok = item.url.startAccessingSecurityScopedResource()
                let info = MusicPlayerCore.probePath(item.url.path)
                if ok { item.url.stopAccessingSecurityScopedResource() }
                guard let info else { continue }
                DispatchQueue.main.async {
                    guard let self, let i = self.tracks.firstIndex(where: { $0.id == item.id }) else { return }
                    self.tracks[i].title = info.title
                    self.tracks[i].artist = info.artist
                    self.tracks[i].duration = info.duration
                }
            }
        }
    }

    func select(_ index: Int) { loadTrack(index, autoplay: true) }

    func removeTracks(at offsets: IndexSet) { for i in offsets.sorted(by: >) { removeTrack(i) } }

    func removeTrack(_ i: Int) {
        guard tracks.indices.contains(i) else { return }
        if tracks.count == 1 { clearPlaylist(); return }
        let wasPlaying = isPlaying
        tracks.remove(at: i)
        if i < currentIndex { currentIndex -= 1 }
        else if i == currentIndex { loadTrack(min(i, tracks.count - 1), autoplay: wasPlaying) }
    }

    func clearPlaylist() {
        core.pause()
        isPlaying = false
        tracks.removeAll()
        currentIndex = -1
        lyrics = []; lyricsSynced = false; currentLyric = -1
        // TASK 1 & 5: Updated placeholder text
        title = "Chưa có bài hát"; artist = "Mở Danh sách phát để thêm nhạc"
        duration = 0; position = 0
        cover = nil; backdrop = nil; coverAccent = nil; coverToken += 1
    }

    private func loadTrack(_ index: Int, autoplay: Bool) {
        guard tracks.indices.contains(index) else { return }
        scopedURL?.stopAccessingSecurityScopedResource()
        currentIndex = index
        hasHandledEnd = false
        let url = tracks[index].url
        let isFile = url.isFileURL
        if isFile { _ = url.startAccessingSecurityScopedResource() }
        scopedURL = isFile ? url : nil

        do {
            try core.loadPath(isFile ? url.path : url.absoluteString)
        } catch {
            title = "Không thể mở tệp"
            artist = error.localizedDescription
            return
        }
        let info = core.trackInfo
        title = info.title
        artist = info.artist
        duration = info.duration
        position = 0
        var fmtParts: [String] = []
        if !info.codecName.isEmpty { fmtParts.append(info.codecName) }
        if info.bitsPerSample > 0 { fmtParts.append("\(info.bitsPerSample)-bit") }
        if info.sampleRate > 0 {
            let khz = Double(info.sampleRate) / 1000.0
            fmtParts.append(abs(khz - khz.rounded()) < 0.05 ? "\(Int(khz.rounded())) kHz" : String(format: "%.1f kHz", khz))
        }
        audioFormatBadge = fmtParts.joined(separator: " · ")
        tracks[index].title = info.title
        tracks[index].artist = info.artist
        tracks[index].duration = info.duration

        let img = info.coverArt.flatMap { UIImage(data: $0) }
        cover = img
        coverAccent = img.flatMap { Self.extractVibrantColor(from: $0) }
        backdrop = img.flatMap { Backdrop.make(from: $0) }
        coverToken += 1

        loadLyrics(for: url, embedded: info.lyrics)

        if autoplay { core.play(); isPlaying = true } else { isPlaying = false }
        // TASK 1: Cập nhật Now Playing ngay sau khi tải bài
        updateNowPlaying()
    }

    // MARK: Lời bài hát
    private func loadLyrics(for url: URL, embedded: String) {
        var text = ""
        if let lrc = lrcByName[url.deletingPathExtension().lastPathComponent.lowercased()] {
            let ok = lrc.startAccessingSecurityScopedResource()
            text = (try? String(contentsOf: lrc, encoding: .utf8)) ?? ""
            if ok { lrc.stopAccessingSecurityScopedResource() }
        }
        if text.isEmpty { text = embedded }                          // không có .lrc -> dùng lời nhúng trong tag
        let parsed = MusicPlayerCore.parseLyrics(text)               // parser C++ dùng chung với Windows
        lyricsSynced = parsed.synced
        lyrics = parsed.lines.enumerated().map {
            LyricLine(id: $0.offset, time: $0.element.time, text: $0.element.text, translit: $0.element.translit)
        }
        currentLyric = -1
    }

    private func lyricIndex(at t: Double) -> Int {
        var lo = 0, hi = lyrics.count - 1, ans = -1
        while lo <= hi {
            let mid = (lo + hi) / 2
            if lyrics[mid].time <= t { ans = mid; lo = mid + 1 } else { hi = mid - 1 }
        }
        return ans
    }

    // MARK: Equalizer
    func setEqEnabled(_ on: Bool) {
        eqEnabled = on
        core.eqEnabled = on
        saveEq()
    }

    func setEqGain(_ band: Int, _ db: Float) {
        guard eqGains.indices.contains(band) else { return }
        eqGains[band] = db
        core.setEqGain(db, forBand: band)
        eqPreset = -1
        if !eqEnabled { setEqEnabled(true) } else { saveEq() }
    }

    func setEqBandCount(_ count: Int) {
        let c = count == 20 ? 20 : 10
        guard c != eqBandCount else { return }
        core.eqBandCount = c
        eqBandCount = c
        eqGains = (0..<c).map { core.eqGain(forBand: $0) }
        saveEq()
    }

    func eqBandLabel(_ band: Int) -> String {
        MusicPlayerCore.eqBandLabel(band, count: eqBandCount)
    }

    func applyPreset(_ index: Int) {
        core.applyEqPreset(index)
        eqGains = (0..<eqBandCount).map { core.eqGain(forBand: $0) }
        eqPreset = index
        setEqEnabled(true)
    }

    private func loadEq() {
        let d = UserDefaults.standard
        let bc = d.integer(forKey: "eq.bandCount") == 20 ? 20 : 10
        eqBandCount = bc
        core.eqBandCount = bc
        if let g = d.array(forKey: "eq.gains") as? [Double], g.count == bc {
            eqGains = g.map { Float($0) }
            for (i, v) in eqGains.enumerated() { core.setEqGain(v, forBand: i) }
        } else {
            eqGains = [Float](repeating: 0, count: bc)
        }
        eqEnabled = d.bool(forKey: "eq.enabled")
        core.eqEnabled = eqEnabled
        eqPreset = d.object(forKey: "eq.preset") as? Int ?? 0
    }

    private func saveEq() {
        let d = UserDefaults.standard
        d.set(eqBandCount, forKey: "eq.bandCount")
        d.set(eqGains.map { Double($0) }, forKey: "eq.gains")
        d.set(eqEnabled, forKey: "eq.enabled")
        d.set(eqPreset, forKey: "eq.preset")
    }

    // MARK: TASK 3 - EQ preset save/load/export/import

    /// Lưu preset hiện tại với tên tuỳ chỉnh vào thư mục EQPresets trong Documents.
    func saveCurrentAsPreset(name: String) {
        let preset: [String: Any] = [
            "version": 1,
            "name": name,
            "enabled": eqEnabled,
            "bandCount": eqBandCount,
            "gains": eqGains.map { Double($0) }
        ]
        if let data = try? JSONSerialization.data(withJSONObject: preset, options: .prettyPrinted),
           let dir = eqPresetsDir() {
            let url = dir.appendingPathComponent("\(name).feq")
            try? data.write(to: url)
            loadUserPresets()
        }
    }

    /// Xuất preset hiện tại ra file .feq tạm thời để share sheet có thể gửi đi.
    func exportPreset(name: String) -> URL? {
        let preset: [String: Any] = [
            "version": 1,
            "name": name,
            "bandCount": eqBandCount,
            "gains": eqGains.map { Double($0) }
        ]
        guard let data = try? JSONSerialization.data(withJSONObject: preset, options: .prettyPrinted) else { return nil }
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("\(name).feq")
        try? data.write(to: url)
        return url
    }

    /// Nhập preset .feq từ URL (file importer hoặc AirDrop, v.v.).
    func importPreset(from url: URL) {
        let isScoped = url.startAccessingSecurityScopedResource()
        defer { if isScoped { url.stopAccessingSecurityScopedResource() } }
        guard let data = try? Data(contentsOf: url),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let gains = json["gains"] as? [Double], (gains.count == 10 || gains.count == 20) else { return }
        let name = (json["name"] as? String) ?? url.deletingPathExtension().lastPathComponent
        if let dir = eqPresetsDir() {
            let dest = dir.appendingPathComponent("\(name).feq")
            try? data.write(to: dest)
            loadUserPresets()
        }
        let c = gains.count >= 20 ? 20 : 10
        if c != eqBandCount {
            core.eqBandCount = c
            eqBandCount = c
        }
        eqGains = gains.map { Float($0) }
        for (i, g) in eqGains.enumerated() { core.setEqGain(g, forBand: i) }
        eqPreset = -1
        setEqEnabled(true)
    }

    /// Trả về URL thư mục chứa các preset người dùng; tạo thư mục nếu chưa có.
    private func eqPresetsDir() -> URL? {
        guard let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first else { return nil }
        let dir = docs.appendingPathComponent("EQPresets")
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    /// Nạp danh sách preset người dùng từ đĩa.
    func loadUserPresets() {
        guard let dir = eqPresetsDir(),
              let files = try? FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil)
        else { return }
        userPresets = files.filter { $0.pathExtension == "feq" }.compactMap { url in
            guard let data = try? Data(contentsOf: url),
                  let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
                  let gains = json["gains"] as? [Double], (gains.count == 10 || gains.count == 20),
                  let name = json["name"] as? String else { return nil }
            return (name: name, gains: gains.map { Float($0) })
        }.sorted { $0.name < $1.name }
    }

    /// Áp dụng user preset theo tên.
    func applyUserPreset(_ preset: (name: String, gains: [Float])) {
        let c = preset.gains.count >= 20 ? 20 : 10
        if c != eqBandCount {
            core.eqBandCount = c
            eqBandCount = c
        }
        eqGains = preset.gains
        for (i, g) in eqGains.enumerated() { core.setEqGain(g, forBand: i) }
        eqPreset = -1
        setEqEnabled(true)
    }

    // MARK: Extensions (.spotiflac-ext / GitHub)
    private func initExtensions() {
        if let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first {
            let dir = docs.appendingPathComponent("Extensions")
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            MusicPlayerCore.extConfigureRoot(dir.path)
        }
        refreshExtensions()
    }

    func refreshExtensions() {
        extensions = MusicPlayerCore.extList()
    }

    func toggleExtensionEnabled(_ extId: String, enabled: Bool) {
        _ = MusicPlayerCore.extSetEnabled(extId, enabled: enabled)
        refreshExtensions()
    }

    func removeExtension(_ extId: String) {
        _ = MusicPlayerCore.extRemove(extId)
        refreshExtensions()
    }

    func importExtensionFile(url: URL) {
        extBusy = true
        extStatus = "Đang cài đặt extension..."
        DispatchQueue.global(qos: .userInitiated).async {
            let scoped = url.startAccessingSecurityScopedResource()
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("ext_\(UUID().uuidString).spotiflac-ext")
            try? FileManager.default.copyItem(at: url, to: tmp)
            let res = MusicPlayerCore.extImportFile(tmp.path)
            try? FileManager.default.removeItem(at: tmp)
            DispatchQueue.main.async {
                self.extBusy = false
                self.extStatus = res.ok ? "Đã cài \(res.imported.count) extension" : res.error
                self.refreshExtensions()
            }
        }
    }

    func importExtensionGitHub(_ repoOrUrl: String) {
        let clean = repoOrUrl.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !clean.isEmpty else { return }
        extBusy = true
        extStatus = "Đang tải từ GitHub..."
        DispatchQueue.global(qos: .userInitiated).async {
            let res = MusicPlayerCore.extImportGitHub(clean)
            DispatchQueue.main.async {
                self.extBusy = false
                self.extStatus = res.ok ? "Đã import \(res.imported.count) extension" : res.error
                self.refreshExtensions()
            }
        }
    }

    func searchExtensions(_ query: String) {
        let q = query.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !q.isEmpty else { return }
        if !extSearchEnabled && !ytMusicDirectEnabled {
            extSearchResults = []
            extStatus = "Tìm kiếm trực tuyến đang tắt trong Cài đặt"
            return
        }
        extBusy = true
        extStatus = "Đang tìm \"\(q)\"..."
        let useExt = extSearchEnabled
        let useYt = ytMusicDirectEnabled
        DispatchQueue.global(qos: .userInitiated).async {
            var err: NSString? = nil
            var combined: [MPCExtTrack] = []
            if useYt {
                combined.append(contentsOf: MusicPlayerCore.extSearchYouTubeDirect(q, error: &err))
            }
            if useExt {
                combined.append(contentsOf: MusicPlayerCore.extSearchAll(q, error: &err))
            }
            DispatchQueue.main.async {
                self.extBusy = false
                self.extSearchResults = combined
                self.extStatus = combined.isEmpty ? ((err as String?) ?? "Không tìm thấy kết quả") : "Tìm thấy \(combined.count) bài"
            }
        }
    }

    func playExtensionTrack(_ tr: MPCExtTrack) {
        extBusy = true
        extStatus = "Đang tải & chuẩn bị: \(tr.title)"
        DispatchQueue.global(qos: .userInitiated).async {
            let dl = MusicPlayerCore.extResolveDownload(tr.sourceExtId, track: tr)
            DispatchQueue.main.async {
                self.extBusy = false
                let resolvedUrl: URL? = dl.url.hasPrefix("/") ? URL(fileURLWithPath: dl.url) : URL(string: dl.url)
                guard dl.ok, let streamUrl = resolvedUrl else {
                    self.extStatus = dl.error.isEmpty ? "Không lấy được link phát" : dl.error
                    return
                }
                let item = TrackItem(url: streamUrl, title: tr.title, artist: tr.artist, duration: Double(tr.durationSec))
                self.tracks.append(item)
                self.loadTrack(self.tracks.count - 1, autoplay: true)
                self.extStatus = "Đang phát: \(tr.title)"
            }
        }
    }

    /// Xoá user preset theo tên.
    func deleteUserPreset(name: String) {
        guard let dir = eqPresetsDir() else { return }
        let url = dir.appendingPathComponent("\(name).feq")
        try? FileManager.default.removeItem(at: url)
        loadUserPresets()
    }

    // MARK: Transport
    func togglePlay() {
        if tracks.isEmpty { return }
        if isPlaying {
            core.pause(); isPlaying = false
            savePlaybackState()
        } else {
            try? AVAudioSession.sharedInstance().setActive(true)
            if !engine.isRunning { try? engine.start() }
            if core.ended { core.seekToSeconds(0) }
            core.play(); isPlaying = true
        }
        // TASK 1: Cập nhật Now Playing khi play/pause
        updateNowPlaying()
    }

    func play()  { if !isPlaying { togglePlay() } }
    func pause() { if isPlaying { togglePlay() } }

    private func rebuildShuffleOrder(anchor: Int?) {
        guard !tracks.isEmpty else {
            shuffleOrder = []
            shuffleCursor = 0
            return
        }
        var rest = Array(0..<tracks.count)
        if let a = anchor, tracks.indices.contains(a) {
            rest.removeAll { $0 == a }
            rest.shuffle()
            shuffleOrder = [a] + rest
        } else {
            rest.shuffle()
            shuffleOrder = rest
        }
        shuffleCursor = 0
    }

    func next(automatic: Bool = false) {
        guard !tracks.isEmpty else { return }
        if automatic && repeatMode == .one {                         // lặp 1 bài
            core.seekToSeconds(0); core.play(); isPlaying = true
            updateNowPlaying()
            return
        }
        var target: Int?
        if shuffle {
            if tracks.count == 1 {
                if !automatic || repeatMode == .all { target = 0 }
            } else {
                if shuffleOrder.count != tracks.count {
                    rebuildShuffleOrder(anchor: tracks.indices.contains(currentIndex) ? currentIndex : nil)
                }
                if shuffleCursor + 1 < shuffleOrder.count {
                    shuffleCursor += 1
                    target = shuffleOrder[shuffleCursor]
                } else if !automatic || repeatMode == .all {
                    let prevTrack = currentIndex
                    rebuildShuffleOrder(anchor: nil)
                    if shuffleOrder.count > 1 && shuffleOrder[0] == prevTrack {
                        shuffleOrder.swapAt(0, 1)
                    }
                    shuffleCursor = 0
                    target = shuffleOrder[0]
                }
            }
        } else if currentIndex + 1 < tracks.count {
            target = currentIndex + 1
        } else if repeatMode == .all {
            target = 0
        }
        if let t = target { loadTrack(t, autoplay: true) }
        else { core.pause(); core.seekToSeconds(0); isPlaying = false; position = 0; updateNowPlaying() }
    }

    func previous() {
        if core.position > 3 {
            core.seekToSeconds(0); updateNowPlaying()
        } else if shuffle && shuffleCursor > 0 && shuffleOrder.indices.contains(shuffleCursor - 1) {
            shuffleCursor -= 1
            loadTrack(shuffleOrder[shuffleCursor], autoplay: true)
        } else if currentIndex > 0 {
            loadTrack(currentIndex - 1, autoplay: true)
        } else {
            core.seekToSeconds(0); updateNowPlaying()
        }
    }

    func toggleShuffle() {
        shuffle.toggle()
        if shuffle {
            rebuildShuffleOrder(anchor: tracks.indices.contains(currentIndex) ? currentIndex : nil)
        }
        UserDefaults.standard.set(shuffle, forKey: "shuffle")
    }

    func cycleRepeat() {
        switch repeatMode {
        case .off: repeatMode = .all
        case .all: repeatMode = .one
        case .one: repeatMode = .off
        }
        UserDefaults.standard.set(repeatMode.rawValue, forKey: "repeatMode")
    }

    func seek(_ seconds: Double) {
        hasHandledEnd = false
        core.seekToSeconds(seconds)
        position = seconds
        // TASK 1: Cập nhật Now Playing sau khi tua
        updateNowPlaying()
    }

    // MARK: 60 Hz tick (chỉ chạy khi sáng màn hình)
    @objc private func tick() {
        let bass = core.copySpectrum(&bandBuffer, count: bandBuffer.count)
        spectrum.objectWillChange.send()
        spectrum.bands = Array(bandBuffer)
        spectrum.bass = bass

        if analyzerOpen {
            let maxF: Float = (analyzerMaxFreq > 20000 && sampleRate >= 96000) ? 48000 : 20000
            let cnt = analyzerBandCount == 10 ? 10 : 20
            if fixedBuffer.count != cnt { fixedBuffer = [Float](repeating: 0, count: cnt) }
            core.copyFixedBands(&fixedBuffer, count: cnt, maxFreq: maxF)
            core.copyScope(&scopeBuffer, count: scopeBuffer.count)
            core.copySpectrogram(&spectroBuffer, bins: spectroBuffer.count, maxFreq: maxF)
            spectrum.fixedBands = fixedBuffer
            spectrum.scope = scopeBuffer
            if isPlaying {
                spectrum.spectrogram.append(spectroBuffer)
                if spectrum.spectrogram.count > 72 { spectrum.spectrogram.removeFirst() }
            }
        }

        let p = core.position
        if abs(p - position) > 0.03 { position = p }
        if isPlaying && abs(p - lastSavedTickSec) >= 3.0 {
            lastSavedTickSec = p
            savePlaybackState()
        }
        if abs(p - lastNowPlayingSyncSec) >= 2.0 {
            lastNowPlayingSyncSec = p
            updateNowPlaying()
        }
        if lyricsSynced && !lyrics.isEmpty {
            let offset = UserDefaults.standard.double(forKey: "lyricOffsetMs") / 1000     // chỉnh trong Cài đặt
            let idx = lyricIndex(at: p + 0.05 + offset)
            if idx != currentLyric { currentLyric = idx }
        }
        if isPlaying && core.ended { handlePlaybackEnded() }         // tự chuyển bài
    }

    // MARK: Lock screen / Control Center
    // TASK 1: updateNowPlaying được gọi sau seek, play, pause, loadTrack
    private func updateNowPlaying() {
        var info: [String: Any] = [
            MPMediaItemPropertyTitle: title,
            MPMediaItemPropertyArtist: artist,
            MPMediaItemPropertyPlaybackDuration: duration,
            MPNowPlayingInfoPropertyElapsedPlaybackTime: core.position,
            MPNowPlayingInfoPropertyDefaultPlaybackRate: 1.0,
            MPNowPlayingInfoPropertyPlaybackRate: isPlaying ? 1.0 : 0.0
        ]
        if let cover {
            info[MPMediaItemPropertyArtwork] = MPMediaItemArtwork(boundsSize: cover.size) { _ in cover }
        }
        let center = MPNowPlayingInfoCenter.default()
        center.nowPlayingInfo = info
        center.playbackState = isPlaying ? .playing : .paused
    }

    private func configureRemoteCommands() {
        UIApplication.shared.beginReceivingRemoteControlEvents()
        let c = MPRemoteCommandCenter.shared()
        c.playCommand.isEnabled = true
        c.pauseCommand.isEnabled = true
        c.togglePlayPauseCommand.isEnabled = true
        c.playCommand.addTarget { [weak self] _ in DispatchQueue.main.async { self?.play() }; return .success }
        c.pauseCommand.addTarget { [weak self] _ in DispatchQueue.main.async { self?.pause() }; return .success }
        c.togglePlayPauseCommand.addTarget { [weak self] _ in DispatchQueue.main.async { self?.togglePlay() }; return .success }
        c.nextTrackCommand.addTarget { [weak self] _ in DispatchQueue.main.async { self?.next() }; return .success }
        c.previousTrackCommand.addTarget { [weak self] _ in DispatchQueue.main.async { self?.previous() }; return .success }
        c.changePlaybackPositionCommand.addTarget { [weak self] event in
            if let e = event as? MPChangePlaybackPositionCommandEvent {
                DispatchQueue.main.async { self?.seek(e.positionTime) }
            }
            return .success
        }
    }
}
