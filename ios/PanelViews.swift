import SwiftUI
import UniformTypeIdentifiers

// MARK: - Lời bài hát (đậm nét hơn + dòng phiên âm nhỏ hơn khi là chữ không phải Latin)
struct LyricsView: View {
    @ObservedObject var vm: PlayerViewModel
    @AppStorage("showTranslit") private var showTranslit = true

    var body: some View {
        if vm.lyrics.isEmpty {
            VStack(spacing: 8) {
                Text("Không có lời bài hát").font(.title3.weight(.bold))
                Text("Chọn kèm tệp .lrc cùng tên với tệp nhạc (vd: bai-hat.mp3 + bai-hat.lrc), hoặc dùng tệp có lời nhúng trong tag.")
                    .font(.footnote).multilineTextAlignment(.center).opacity(0.6)
            }
            .padding(32)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        } else {
            ZStack(alignment: .topTrailing) {
                ScrollViewReader { proxy in
                    ScrollView(showsIndicators: false) {
                        LazyVStack(alignment: .leading, spacing: 20) {
                            ForEach(vm.lyrics) { line in
                                VStack(alignment: .leading, spacing: 4) {
                                    Text(line.text.isEmpty ? "♪" : line.text)
                                        .font(.system(size: 27, weight: .heavy))
                                    if showTranslit && !line.translit.isEmpty {
                                        Text(line.translit)
                                            .font(.system(size: 15, weight: .bold))
                                            .opacity(0.82)
                                    }
                                }
                                .opacity(opacity(for: line.id))
                                .blur(radius: vm.lyricsSynced ? CGFloat(min(2, abs(line.id - vm.currentLyric))) : 0)
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .contentShape(Rectangle())
                                .id(line.id)
                                .onTapGesture {
                                    if vm.lyricsSynced && line.time >= 0 {
                                        vm.seek(max(0, line.time - UserDefaults.standard.double(forKey: "lyricOffsetMs") / 1000))
                                    }
                                }
                            }
                        }
                        .padding(.horizontal, 24)
                        .padding(.top, 56)
                        .padding(.bottom, 120)
                    }
                    .onChange(of: vm.currentLyric) { idx in
                        guard vm.lyricsSynced, idx >= 0 else { return }
                        withAnimation(.easeInOut(duration: 0.42)) { proxy.scrollTo(idx, anchor: UnitPoint(x: 0.5, y: 0.35)) }
                    }
                    .onAppear {
                        if vm.lyricsSynced, vm.currentLyric >= 0 { proxy.scrollTo(vm.currentLyric, anchor: UnitPoint(x: 0.5, y: 0.35)) }
                    }
                }

                Button { showTranslit.toggle() } label: {
                    Text("文A")
                        .font(.system(size: 13, weight: .bold))
                        .padding(.horizontal, 12).padding(.vertical, 6)
                        .background(showTranslit ? vm.accentColor : Color.primary.opacity(0.14), in: Capsule())
                        .foregroundStyle(showTranslit ? Color.white : Color.primary)
                }
                .buttonStyle(.plain)
                .padding(.top, 10)
                .padding(.trailing, 20)
            }
        }
    }

    private func opacity(for id: Int) -> Double {
        guard vm.lyricsSynced else { return 0.92 }
        return id == vm.currentLyric ? 1.0 : 0.38
    }
}

// MARK: - Danh sách phát
struct QueueView: View {
    @ObservedObject var vm: PlayerViewModel
    let onAdd: () -> Void

    var body: some View {
        VStack(spacing: 10) {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Danh sách phát").font(.title3.bold())
                    Text("\(vm.tracks.count) bài").font(.caption).opacity(0.6)
                }
                Spacer()
                chip("Xoá hết") { vm.clearPlaylist() }
                chip("Thêm", action: onAdd)
            }
            .padding(.horizontal, 20)

            if vm.tracks.isEmpty {
                Text("Chưa có bài hát\nNhấn “Thêm” để chọn nhạc")
                    .multilineTextAlignment(.center).opacity(0.6)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                List {
                    ForEach(Array(vm.tracks.enumerated()), id: \.element.id) { i, t in
                        HStack(spacing: 12) {
                            Group {
                                if i == vm.currentIndex { Image(systemName: "music.note") } else { Text("\(i + 1)").opacity(0.5) }
                            }
                            .frame(width: 24)
                            VStack(alignment: .leading, spacing: 2) {
                                Text(t.title).font(.system(size: 16, weight: .semibold)).lineLimit(1)
                                if !t.artist.isEmpty { Text(t.artist).font(.system(size: 13)).opacity(0.6).lineLimit(1) }
                            }
                            Spacer()
                            if t.duration > 0 { Text(PlayerProgressBar.format(t.duration)).font(.caption.monospacedDigit()).opacity(0.6) }
                        }
                        .contentShape(Rectangle())
                        .onTapGesture { vm.select(i) }
                        .listRowBackground(i == vm.currentIndex ? vm.accentColor.opacity(0.20) : Color.clear)
                        .listRowSeparator(.hidden)
                    }
                    .onDelete { vm.removeTracks(at: $0) }
                }
                .listStyle(.plain)
                .scrollContentBackground(.hidden)
            }
        }
        .onAppear { vm.scanDocuments() }
    }

    private func chip(_ text: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(text).font(.system(size: 13, weight: .semibold))
                .padding(.horizontal, 12).padding(.vertical, 7)
                .background(Color.primary.opacity(0.12), in: Capsule())
        }
        .buttonStyle(.plain)
    }
}

// MARK: - Equalizer
struct EQView: View {
    @ObservedObject var vm: PlayerViewModel
    @State private var showSaveAlert = false
    @State private var presetName = ""
    @State private var exportURL: URL? = nil
    @State private var showShareSheet = false
    @State private var showFileImporter = false

    private let presets = MusicPlayerCore.eqPresetNames()

    var body: some View {
        VStack(spacing: 14) {
            HStack {
                Text("Equalizer").font(.title3.bold())
                Spacer()
                Toggle("", isOn: Binding(get: { vm.eqEnabled }, set: { vm.setEqEnabled($0) }))
                    .labelsHidden().tint(.green)
            }

            // Chọn chế độ 10 dải / 20 dải chi tiết
            Picker("Số dải tần", selection: Binding(get: { vm.eqBandCount }, set: { vm.setEqBandCount($0) })) {
                Text("10 dải chuẩn").tag(10)
                Text("20 dải chi tiết").tag(20)
            }
            .pickerStyle(.segmented)

            // Presets mặc định
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    ForEach(presets.indices, id: \.self) { i in
                        Button { vm.applyPreset(i) } label: {
                            Text(presets[i]).font(.system(size: 14, weight: .semibold))
                                .padding(.horizontal, 14).padding(.vertical, 8)
                                .background(vm.eqPreset == i ? vm.accentColor : Color.primary.opacity(0.12), in: Capsule())
                                .foregroundStyle(vm.eqPreset == i ? Color.white : Color.primary)
                        }
                        .buttonStyle(.plain)
                    }
                }
            }

            // Presets của người dùng (.FEQ)
            if !vm.userPresets.isEmpty {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 8) {
                        ForEach(vm.userPresets.indices, id: \.self) { i in
                            let p = vm.userPresets[i]
                            Button {
                                vm.applyUserPreset(p)
                            } label: {
                                HStack(spacing: 4) {
                                    Image(systemName: "bookmark.fill").font(.system(size: 10))
                                    Text(p.name).font(.system(size: 13, weight: .semibold))
                                }
                                .padding(.horizontal, 12).padding(.vertical, 6)
                                .background(Color.primary.opacity(0.14), in: Capsule())
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
            }

            // 10 hoặc 20 thanh trượt
            if vm.eqBandCount <= 10 {
                HStack(spacing: 0) {
                    ForEach(0..<vm.eqBandCount, id: \.self) { b in
                        EQBandSlider(gain: b < vm.eqGains.count ? vm.eqGains[b] : 0,
                                     label: vm.eqBandLabel(b),
                                     onChange: { vm.setEqGain(b, $0) },
                                     onReset: { vm.setEqGain(b, 0) })
                    }
                }
                .frame(maxHeight: 270)
                .opacity(vm.eqEnabled ? 1 : 0.45)
            } else {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        ForEach(0..<vm.eqBandCount, id: \.self) { b in
                            EQBandSlider(gain: b < vm.eqGains.count ? vm.eqGains[b] : 0,
                                         label: vm.eqBandLabel(b),
                                         onChange: { vm.setEqGain(b, $0) },
                                         onReset: { vm.setEqGain(b, 0) })
                                .frame(width: 38)
                        }
                    }
                }
                .frame(maxHeight: 270)
                .opacity(vm.eqEnabled ? 1 : 0.45)
            }

            // Nút Lưu Preset, Nhập .FEQ và Xuất .FEQ
            HStack(spacing: 10) {
                Button {
                    showSaveAlert = true
                } label: {
                    Label("Lưu preset", systemImage: "square.and.arrow.down")
                        .font(.system(size: 13, weight: .semibold))
                        .padding(.horizontal, 12).padding(.vertical, 8)
                        .background(Color.primary.opacity(0.12), in: Capsule())
                }

                Button {
                    showFileImporter = true
                } label: {
                    Label("Nhập .FEQ", systemImage: "arrow.down.doc")
                        .font(.system(size: 13, weight: .semibold))
                        .padding(.horizontal, 12).padding(.vertical, 8)
                        .background(Color.primary.opacity(0.12), in: Capsule())
                }

                Button {
                    if let url = vm.exportPreset(name: "FMusic_Preset") {
                        exportURL = url
                        showShareSheet = true
                    }
                } label: {
                    Label("Xuất .FEQ", systemImage: "square.and.arrow.up")
                        .font(.system(size: 13, weight: .semibold))
                        .padding(.horizontal, 12).padding(.vertical, 8)
                        .background(Color.primary.opacity(0.12), in: Capsule())
                }
            }
            .buttonStyle(.plain)

            Text("Kéo để chỉnh · chạm hai lần để về 0 dB").font(.footnote).opacity(0.5)

            VStack(alignment: .leading, spacing: 8) {
                Text("Tần số lấy mẫu (DAC output)").font(.subheadline.weight(.semibold))
                Picker("Tần số lấy mẫu", selection: Binding(get: { vm.sampleRate }, set: { vm.setSampleRate($0) })) {
                    Text("44,100 Hz").tag(44100)
                    Text("48,000 Hz").tag(48000)
                    Text("96,000 Hz").tag(96000)
                }
                .pickerStyle(.segmented)
            }
            .padding(.top, 4)

            Spacer(minLength: 0)
        }
        .padding(.horizontal, 20)
        .alert("Lưu Preset EQ", isPresented: $showSaveAlert) {
            TextField("Tên preset", text: $presetName)
                .foregroundStyle(Color.primary)
            Button("Lưu") {
                if !presetName.trimmingCharacters(in: .whitespaces).isEmpty {
                    vm.saveCurrentAsPreset(name: presetName.trimmingCharacters(in: .whitespaces))
                    presetName = ""
                }
            }
            Button("Huỷ", role: .cancel) { presetName = "" }
        }
        .environment(\.colorScheme, .dark)
        .fileImporter(isPresented: $showFileImporter, allowedContentTypes: [.data, .json]) { result in
            if let url = try? result.get() {
                vm.importPreset(from: url)
            }
        }
        .sheet(isPresented: $showShareSheet) {
            if let exportURL {
                ShareSheet(items: [exportURL])
            }
        }
    }
}

struct ShareSheet: UIViewControllerRepresentable {
    let items: [Any]
    func makeUIViewController(context: Context) -> UIActivityViewController {
        UIActivityViewController(activityItems: items, applicationActivities: nil)
    }
    func updateUIViewController(_ uiViewController: UIActivityViewController, context: Context) {}
}

struct EQBandSlider: View {
    let gain: Float
    let label: String
    let onChange: (Float) -> Void
    let onReset: () -> Void

    var body: some View {
        VStack(spacing: 6) {
            Text(String(format: gain == gain.rounded() ? "%+.0f" : "%+.1f", gain))
                .font(.system(size: 10).monospacedDigit()).opacity(0.7)
                .frame(height: 14)
            GeometryReader { geo in
                let w = geo.size.width, h = geo.size.height
                let y = h * (1 - CGFloat((gain + 12) / 24))
                ZStack {
                    Capsule().fill(Color.primary.opacity(0.20)).frame(width: 4, height: h)
                    Capsule().fill(Color.primary.opacity(0.85))
                        .frame(width: 4, height: max(2, abs(y - h / 2)))
                        .position(x: w / 2, y: (y + h / 2) / 2)
                    Circle().fill(Color.primary).frame(width: 20, height: 20).position(x: w / 2, y: y)
                }
                .frame(width: w, height: h)
                .contentShape(Rectangle())
                .gesture(
                    DragGesture(minimumDistance: 0).onChanged { v in
                        let f = 1 - min(max(v.location.y / h, 0), 1)
                        var db = Float(f) * 24 - 12
                        db = (db * 2).rounded() / 2                      // bước 0.5 dB
                        if abs(db) < 0.4 { db = 0 }
                        onChange(db)
                    }
                )
                .simultaneousGesture(TapGesture(count: 2).onEnded { onReset() })
            }
            Text(label).font(.system(size: 10)).opacity(0.6).frame(height: 14)
        }
        .frame(maxWidth: .infinity)
    }
}
