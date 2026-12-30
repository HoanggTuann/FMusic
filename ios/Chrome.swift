import SwiftUI
import UniformTypeIdentifiers
import WebKit

// MARK: - Liquid Glass
extension View {
    /// iOS 26+: Liquid Glass thật (cần Xcode 26). Các bản cũ hơn: kính mờ (material) có viền sáng mảnh.
    @ViewBuilder
    func glassBackground<S: Shape>(in shape: S, interactive: Bool = false) -> some View {
        #if compiler(>=6.2)
        if #available(iOS 26.0, *) {
            self.glassEffect(interactive ? .regular.interactive() : .regular, in: shape)
        } else {
            self.background(.ultraThinMaterial, in: shape)
                .overlay(shape.stroke(Color.primary.opacity(0.14), lineWidth: 0.5))
        }
        #else
        self.background(.ultraThinMaterial, in: shape)
            .overlay(shape.stroke(Color.primary.opacity(0.14), lineWidth: 0.5))
        #endif
    }
}

// MARK: - Các mục của thanh dưới
// v1.3.1: Dock rút gọn 4 ô (Đang phát, Danh sách, Tìm kiếm, Cài đặt); EQ & Lời truy cập từ Đang phát
enum AppTab: Int, CaseIterable {
    case nowPlaying, lyrics, queue, eq, search, settings

    static let dockTabs: [AppTab] = [.nowPlaying, .queue, .search, .settings]

    var title: String {
        switch self {
        case .nowPlaying: return "Đang phát"
        case .lyrics:     return "Lời"
        case .queue:      return "Danh sách"
        case .eq:         return "EQ"
        case .search:     return "Tìm kiếm"
        case .settings:   return "Cài đặt"
        }
    }
    var symbol: String {
        switch self {
        case .nowPlaying: return "music.note"
        case .lyrics:     return "quote.bubble"
        case .queue:      return "list.bullet"
        case .eq:         return "slider.horizontal.3"
        case .search:     return "magnifyingglass"
        case .settings:   return "gearshape"
        }
    }
}

struct GlassTabBar: View {
    @Binding var tab: AppTab
    var accent: Color = .green
    @Namespace private var ns

    var body: some View {
        HStack(spacing: 0) {
            ForEach(AppTab.dockTabs, id: \.self) { t in
                let isSelected = (tab == t)
                Button {
                    withAnimation(.spring(response: 0.35, dampingFraction: 0.8)) { tab = t }
                } label: {
                    VStack(spacing: 3) {
                        Image(systemName: t.symbol).font(.system(size: 20, weight: isSelected ? .bold : .semibold))
                        Text(t.title).font(.system(size: 10, weight: isSelected ? .bold : .semibold)).lineLimit(1).minimumScaleFactor(0.75)
                    }
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 8)
                    .foregroundStyle(isSelected ? accent : accent.opacity(0.78))
                    .background {
                        if isSelected {
                            Capsule().fill(accent.opacity(0.28)).matchedGeometryEffect(id: "selection", in: ns)
                        }
                    }
                }
                .buttonStyle(.plain)
            }
        }
        .padding(6)
        .background(accent.opacity(0.10), in: Capsule())
        .glassBackground(in: Capsule(), interactive: true)
        .padding(.horizontal, 16)
    }
}

struct MiniPlayer: View {
    @ObservedObject var vm: PlayerViewModel
    let onTap: () -> Void

    var body: some View {
        HStack(spacing: 12) {
            Group {
                if let c = vm.cover { Image(uiImage: c).resizable().scaledToFill() }
                else { Color.primary.opacity(0.10).overlay(Image(systemName: "music.note").opacity(0.7)) }
            }
            .frame(width: 44, height: 44)
            .clipShape(RoundedRectangle(cornerRadius: 9, style: .continuous))

            VStack(alignment: .leading, spacing: 1) {
                Text(vm.title).font(.system(size: 15, weight: .semibold)).lineLimit(1)
                Text(vm.artist).font(.system(size: 12)).opacity(0.6).lineLimit(1)
            }
            Spacer(minLength: 8)
            Button { vm.togglePlay() } label: {
                Image(systemName: vm.isPlaying ? "pause.fill" : "play.fill").font(.system(size: 22)).frame(width: 36, height: 36)
            }
            Button { vm.next() } label: {
                Image(systemName: "forward.fill").font(.system(size: 20)).frame(width: 36, height: 36)
            }
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 12)
        .padding(.vertical, 8)
        .glassBackground(in: Capsule())
        .padding(.horizontal, 16)
        .contentShape(Rectangle())
        .onTapGesture(perform: onTap)
    }
}

// MARK: - Root
struct ContentView: View {
    @StateObject private var vm = PlayerViewModel()
    @State private var tab: AppTab = .nowPlaying
    @State private var showImporter = false
    @State private var importAppend = false
    @State private var inlineLyrics = false
    @AppStorage("ambientBackground") private var ambient = true
    @AppStorage("showCoverArt") private var showCover = true
    @AppStorage("spectrumRing") private var spectrumRing = true
    @AppStorage("coverZoom") private var coverZoom = true

    private var importTypes: [UTType] {
        var types: [UTType] = [
            .audio,
            UTType(filenameExtension: "lrc") ?? .plainText,
            UTType(filenameExtension: "feq") ?? .json,
            UTType(filenameExtension: "spotiflac-ext") ?? .zip
        ]
        for ext in ["opus", "ogg", "flac", "wv", "ape", "webm", "m4a", "mp3", "wav"] {
            if let ut = UTType(filenameExtension: ext) {
                types.append(ut)
            }
        }
        return types
    }

    var body: some View {
        ZStack {
            AmbientBackground(image: ambient ? vm.backdrop : nil, token: vm.coverToken, lightMode: vm.lightMode)

            Group {
                switch tab {
                case .nowPlaying: nowPlaying
                case .lyrics:     LyricsView(vm: vm)
                case .queue:      QueueView(vm: vm) { importAppend = true; showImporter = true }
                case .eq:         EQView(vm: vm)
                case .search:     ExtensionsView(vm: vm)
                case .settings:   SettingsView(vm: vm)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .padding(.top, 8)
            .transition(.opacity)
        }
        .animation(.easeInOut(duration: 0.25), value: tab)
        .safeAreaInset(edge: .bottom, spacing: 8) {
            VStack(spacing: 8) {
                if tab != .nowPlaying && !vm.tracks.isEmpty {
                    MiniPlayer(vm: vm) { withAnimation { tab = .nowPlaying } }
                }
                GlassTabBar(tab: $tab, accent: vm.accentColor)
            }
            .padding(.bottom, 4)
        }
        .foregroundStyle(vm.lightMode ? Color.black : Color.white)
        .preferredColorScheme(vm.lightMode ? .light : .dark)
        .tint(vm.accentColor)
        .onAppear { vm.scanDocuments() }
        .fileImporter(isPresented: $showImporter, allowedContentTypes: importTypes, allowsMultipleSelection: true) { result in
            if case .success(let urls) = result {
                if let extUrl = urls.first(where: { $0.pathExtension.lowercased() == "spotiflac-ext" }) {
                    vm.importExtensionFile(url: extUrl)
                } else if let feq = urls.first(where: { $0.pathExtension.lowercased() == "feq" }) {
                    vm.importPreset(from: feq)
                } else {
                    importAppend ? vm.addFiles(urls) : vm.openFiles(urls)
                }
            }
        }
    }

    private var nowPlaying: some View {
        VStack(spacing: 0) {
            Group {
                if inlineLyrics {
                    LyricsView(vm: vm)
                } else {
                    ArtworkStage(cover: vm.cover, isPlaying: vm.isPlaying, showCover: showCover,
                                 showSpectrum: spectrumRing, coverZoom: coverZoom, spectrum: vm.spectrum)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .animation(.easeInOut(duration: 0.24), value: inlineLyrics)

            VStack(alignment: .leading, spacing: 14) {
                HStack(alignment: .center, spacing: 10) {
                    VStack(alignment: .leading, spacing: 3) {
                        Text(vm.title).font(.system(size: 23, weight: .heavy)).lineLimit(1)
                        Text(vm.artist).font(.system(size: 16, weight: .medium)).opacity(0.72).lineLimit(1)
                    }
                    Spacer(minLength: 4)
                    Button { vm.analyzerOpen = true } label: {
                        Image(systemName: "ellipsis")
                            .font(.system(size: 15, weight: .bold))
                            .frame(width: 34, height: 34)
                            .background(vm.accentColor.opacity(0.22), in: Circle())
                            .foregroundStyle(vm.accentColor)
                    }
                    .buttonStyle(.plain)
                }
                PlayerProgressBar(position: vm.position, duration: vm.duration, formatBadge: vm.audioFormatBadge, accent: vm.accentColor) {
                    vm.seek($0)
                }
                controls
            }
            .sheet(isPresented: $vm.analyzerOpen) {
                AudioAnalyzerSheet(vm: vm)
            }
            .padding(.horizontal, 24)
            .padding(.top, 8)
            .padding(.bottom, 8)
        }
    }

    private var controls: some View {
        VStack(spacing: 12) {
            HStack(spacing: 12) {
                Button { vm.previous() } label: {
                    Image(systemName: "backward.fill")
                        .font(.system(size: 22))
                        .frame(maxWidth: .infinity).frame(height: 58)
                        .background(Color.primary.opacity(0.12), in: Capsule())
                }
                Button { vm.togglePlay() } label: {
                    Image(systemName: vm.isPlaying ? "pause.fill" : "play.fill")
                        .font(.system(size: 26))
                        .foregroundStyle(Color.white)
                        .frame(maxWidth: .infinity).frame(height: 62)
                        .background(vm.accentColor.opacity(0.92), in: Capsule())
                }
                Button { vm.next() } label: {
                    Image(systemName: "forward.fill")
                        .font(.system(size: 22))
                        .frame(maxWidth: .infinity).frame(height: 58)
                        .background(Color.primary.opacity(0.12), in: Capsule())
                }
            }
            HStack {
                Button { inlineLyrics.toggle() } label: {
                    Image(systemName: "quote.bubble")
                        .font(.system(size: 17, weight: .semibold))
                        .frame(width: 42, height: 42)
                        .background(inlineLyrics ? vm.accentColor : Color.primary.opacity(0.12), in: Circle())
                        .foregroundStyle(inlineLyrics ? Color.white : Color.primary)
                }
                Spacer()
                HStack(spacing: 4) {
                    Button { vm.toggleShuffle() } label: {
                        Image(systemName: "shuffle")
                            .font(.system(size: 17, weight: .semibold))
                            .frame(width: 42, height: 34)
                            .background(vm.shuffle ? vm.accentColor.opacity(0.32) : Color.clear, in: Capsule())
                            .foregroundStyle(vm.shuffle ? vm.accentColor : Color.primary.opacity(0.6))
                    }
                    Button { vm.cycleRepeat() } label: {
                        Image(systemName: vm.repeatMode == .one ? "repeat.1" : "repeat")
                            .font(.system(size: 17, weight: .semibold))
                            .frame(width: 42, height: 34)
                            .background(vm.repeatMode != .off ? vm.accentColor.opacity(0.32) : Color.clear, in: Capsule())
                            .foregroundStyle(vm.repeatMode == .off ? Color.primary.opacity(0.6) : vm.accentColor)
                    }
                }
                .padding(4)
                .background(Color.primary.opacity(0.10), in: Capsule())
                Spacer()
                Button { withAnimation { tab = .eq } } label: {
                    Image(systemName: "slider.horizontal.3")
                        .font(.system(size: 17, weight: .semibold))
                        .frame(width: 42, height: 42)
                        .background(Color.primary.opacity(0.12), in: Circle())
                }
            }
        }
        .buttonStyle(.plain)
    }
}

// MARK: - Cài đặt
struct SettingsView: View {
    @ObservedObject var vm: PlayerViewModel
    @AppStorage("ambientBackground") private var ambient = true
    @AppStorage("showCoverArt") private var showCover = true
    @AppStorage("spectrumRing") private var spectrumRing = true
    @AppStorage("coverZoom") private var coverZoom = true
    @AppStorage("showTranslit") private var showTranslit = true
    @AppStorage("lyricOffsetMs") private var lyricOffset = 0.0
    @State private var showExtImporter = false
    @State private var showGitHubAlert = false
    @State private var showYtAuthSheet = false
    @State private var repoInput = ""

    private var extTypes: [UTType] {
        [UTType(filenameExtension: "spotiflac-ext") ?? .zip, UTType(filenameExtension: "sflx") ?? .zip, .zip, .data]
    }

    var body: some View {
        ScrollView(showsIndicators: false) {
            VStack(spacing: 14) {
                Text("Cài đặt").font(.title2.bold()).frame(maxWidth: .infinity, alignment: .leading)

                card {
                    Toggle("Giao diện sáng", isOn: Binding(get: { vm.lightMode }, set: { vm.setLightMode($0) }))
                    Divider().opacity(0.3)
                    Toggle("Màu tự động theo ảnh bìa", isOn: Binding(get: { vm.autoCoverColor }, set: { vm.setAutoCoverColor($0) }))
                    Divider().opacity(0.3)
                    VStack(alignment: .leading, spacing: 8) {
                        Text("Phối màu giao diện").font(.system(size: 14, weight: .semibold))
                        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10), count: 5), spacing: 10) {
                            ForEach(0..<PlayerViewModel.paletteColors.count, id: \.self) { idx in
                                Button {
                                    vm.setAccentPalette(idx)
                                } label: {
                                    Circle()
                                        .fill(PlayerViewModel.paletteColors[idx])
                                        .frame(width: 28, height: 28)
                                        .overlay(
                                            Circle().stroke(Color.primary, lineWidth: vm.accentPalette == idx ? 2.5 : 0)
                                        )
                                }
                                .buttonStyle(.plain)
                            }
                        }
                    }
                    Divider().opacity(0.3)
                    Toggle("Phát tiếp từ lúc đóng app", isOn: Binding(get: { vm.resumeOnLaunch }, set: { vm.setResumeOnLaunch($0) }))
                    Divider().opacity(0.3)
                    Toggle("Nghe trực tiếp YouTube Music (kbps cao nhất)", isOn: Binding(get: { vm.ytMusicDirectEnabled }, set: { vm.setYtMusicDirectEnabled($0) }))
                    Divider().opacity(0.3)
                    HStack {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("Xác thực YouTube Music").font(.system(size: 14, weight: .semibold))
                            Text(vm.hasYouTubeAuth ? "Đã lưu phiên xác thực" : "Xác minh không phải bot / đăng nhập")
                                .font(.caption2).opacity(0.65)
                        }
                        Spacer()
                        if vm.hasYouTubeAuth {
                            Button("Xoá") { vm.setYouTubeCookie("") }
                                .font(.caption.weight(.semibold))
                                .foregroundStyle(.red)
                        }
                        Button(vm.hasYouTubeAuth ? "Cập nhật" : "Xác thực") { showYtAuthSheet = true }
                            .font(.caption.weight(.bold))
                            .padding(.horizontal, 10).padding(.vertical, 5)
                            .background(vm.accentColor.opacity(0.24), in: Capsule())
                    }
                    Divider().opacity(0.3)
                    Toggle("Tìm kiếm bằng Tiện ích (Extension)", isOn: Binding(get: { vm.extSearchEnabled }, set: { vm.setExtSearchEnabled($0) }))
                }

                card {
                    Toggle("Nền ambient động", isOn: $ambient)
                    Divider().opacity(0.3)
                    Toggle("Hiển thị ảnh bìa bài hát", isOn: $showCover)
                    Divider().opacity(0.3)
                    Toggle("Sóng âm (độc lập ảnh bìa)", isOn: $spectrumRing)
                    Divider().opacity(0.3)
                    Toggle("Zoom ảnh bìa khi phát/dừng", isOn: $coverZoom)
                    Divider().opacity(0.3)
                    Toggle("Phiên âm lời bài hát", isOn: $showTranslit)
                }

                // Thư mục Tiện ích đặt trong Cài đặt với nút "+" bo tròn ở trên cùng
                card {
                    HStack {
                        Text("Tiện ích").font(.system(size: 16, weight: .bold))
                        Spacer()
                        Menu {
                            Button("Chọn tệp .spotiflac-ext / .sflx") { showExtImporter = true }
                            Button("Import từ GitHub Repo") { showGitHubAlert = true }
                        } label: {
                            Image(systemName: "plus")
                                .font(.system(size: 15, weight: .bold))
                                .foregroundStyle(.white)
                                .frame(width: 30, height: 30)
                                .background(vm.accentColor, in: Circle())
                        }
                    }

                    if !vm.extStatus.isEmpty {
                        Text(vm.extStatus)
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(Color(red: 0.70, green: 0.92, blue: 1.0))
                    }

                    if vm.extensions.isEmpty {
                        Text("Chưa có tiện ích nào. Nhấn \"+\" để thêm từ tệp hoặc GitHub Repo.")
                            .font(.footnote).opacity(0.6)
                    } else {
                        ForEach(vm.extensions, id: \.extId) { ext in
                            Divider().opacity(0.25)
                            HStack(spacing: 10) {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text("\(ext.displayName) v\(ext.version)")
                                        .font(.system(size: 14, weight: .semibold)).lineLimit(1)
                                    Text(ext.descText.isEmpty ? ext.extId : ext.descText)
                                        .font(.caption2).opacity(0.6).lineLimit(1)
                                }
                                Spacer()
                                Toggle("", isOn: Binding(
                                    get: { ext.enabled },
                                    set: { vm.toggleExtensionEnabled(ext.extId, enabled: $0) }
                                ))
                                .labelsHidden().tint(vm.accentColor)
                                Button { vm.removeExtension(ext.extId) } label: {
                                    Image(systemName: "trash")
                                        .font(.system(size: 12, weight: .semibold))
                                        .foregroundStyle(.red.opacity(0.9))
                                        .padding(7)
                                        .background(Color.primary.opacity(0.10), in: Circle())
                                }
                                .buttonStyle(.plain)
                            }
                        }
                    }
                }

                card {
                    HStack {
                        Text("Lệch thời gian lời")
                        Spacer()
                        Text("\(lyricOffset > 0 ? "+" : "")\(Int(lyricOffset)) ms").opacity(0.6).monospacedDigit()
                    }
                    Slider(value: $lyricOffset, in: -2000...2000, step: 50).tint(vm.accentColor)
                    Text("Dương: lời hiện sớm hơn · Âm: lời hiện muộn hơn").font(.caption).opacity(0.5)
                }

                card {
                    Button(role: .destructive) { vm.clearPlaylist() } label: {
                        Text("Xoá danh sách phát").frame(maxWidth: .infinity, alignment: .leading)
                    }
                }

                card {
                    Text("Phiên bản: 1.5.0").font(.system(size: 16, weight: .bold))
                    Text("Trình giải mã: \(vm.backendName)").font(.system(size: 14, weight: .semibold)).opacity(0.88)
                    Text("GitHub: https://github.com/HoanggTuann/FMusic\nMã nguồn mở đa nền tảng (Windows · Android · iOS)")
                        .font(.footnote).opacity(0.65)
                    Text("Cập nhật v1.5.0: Giao diện Mornye tự động trích xuất màu theo ảnh bìa, đồ thị đường cong EQ, và sửa xác thực YouTube Music (SAPISIDHASH).")
                        .font(.footnote).opacity(0.72)
                }
            }
            .tint(vm.accentColor)
            .padding(.horizontal, 20)
            .padding(.bottom, 24)
        }
        .fileImporter(isPresented: $showExtImporter, allowedContentTypes: extTypes, allowsMultipleSelection: false) { result in
            if case .success(let urls) = result, let first = urls.first {
                vm.importExtensionFile(url: first)
            }
        }
        .alert("Import từ GitHub", isPresented: $showGitHubAlert) {
            TextField("owner/repo hoặc URL registry.json", text: $repoInput)
            Button("Import") {
                vm.importExtensionGitHub(repoInput)
                repoInput = ""
            }
            Button("Huỷ", role: .cancel) {}
        }
        .sheet(isPresented: $showYtAuthSheet) {
            YouTubeAuthSheet(accent: vm.accentColor) { cookieStr in
                if !cookieStr.isEmpty { vm.setYouTubeCookie(cookieStr) }
                showYtAuthSheet = false
            } onCancel: {
                showYtAuthSheet = false
            }
        }
    }

    private func card<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        VStack(alignment: .leading, spacing: 12, content: content)
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(vm.accentColor.opacity(vm.lightMode ? 0.11 : 0.13), in: RoundedRectangle(cornerRadius: 22, style: .continuous))
            .glassBackground(in: RoundedRectangle(cornerRadius: 22, style: .continuous))
    }
}

private struct YouTubeAuthWebView: UIViewRepresentable {
    let url: URL
    func makeUIView(context: Context) -> WKWebView {
        let wv = WKWebView(frame: .zero)
        wv.customUserAgent = "Mozilla/5.0 (iPhone; CPU iPhone OS 18_1 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.1 Mobile/15E148 Safari/604.1"
        wv.load(URLRequest(url: url))
        return wv
    }
    func updateUIView(_ uiView: WKWebView, context: Context) {}
}

private struct YouTubeAuthSheet: View {
    let accent: Color
    let onSave: (String) -> Void
    let onCancel: () -> Void

    var body: some View {
        NavigationView {
            YouTubeAuthWebView(url: URL(string: "https://music.youtube.com")!)
                .navigationTitle("Xác thực YouTube Music")
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button("Đóng", action: onCancel)
                    }
                    ToolbarItem(placement: .confirmationAction) {
                        Button("Lưu phiên") {
                            WKWebsiteDataStore.default().httpCookieStore.getAllCookies { cookies in
                                let yt = cookies.filter {
                                    $0.domain.contains("youtube.com") || $0.domain.contains("google.com")
                                }
                                let header = yt.map { "\($0.name)=\($0.value)" }.joined(separator: "; ")
                                DispatchQueue.main.async { onSave(header) }
                            }
                        }
                        .tint(accent)
                    }
                }
        }
    }
}
