import SwiftUI
import UniformTypeIdentifiers

struct ExtensionsView: View {
    @ObservedObject var vm: PlayerViewModel
    @State private var searchQuery = ""
    @State private var showGitHubAlert = false
    @State private var repoInput = ""
    @State private var showExtImporter = false

    private var extTypes: [UTType] {
        [UTType(filenameExtension: "spotiflac-ext") ?? .zip, .zip, .data]
    }

    var body: some View {
        ScrollView(showsIndicators: false) {
            VStack(alignment: .leading, spacing: 14) {
                HStack {
                    Text("Tiện ích (.spotiflac-ext)")
                        .font(.title2.bold())
                    Spacer()
                    if vm.extBusy {
                        ProgressView().tint(.white)
                    }
                }

                HStack(spacing: 10) {
                    Button { showExtImporter = true } label: {
                        Text("Chọn .spotiflac-ext")
                            .font(.system(size: 13, weight: .semibold))
                            .frame(maxWidth: .infinity).padding(.vertical, 11)
                            .background(Color.white.opacity(0.16), in: Capsule())
                    }
                    Button { showGitHubAlert = true } label: {
                        Text("Import GitHub Repo")
                            .font(.system(size: 13, weight: .semibold))
                            .frame(maxWidth: .infinity).padding(.vertical, 11)
                            .background(Color.green.opacity(0.85), in: Capsule())
                    }
                }
                .buttonStyle(.plain)

                HStack(spacing: 8) {
                    TextField("Tìm bài hát qua extension...", text: $searchQuery)
                        .textFieldStyle(.plain)
                        .submitLabel(.search)
                        .onSubmit { vm.searchExtensions(searchQuery) }
                    Button("Tìm") { vm.searchExtensions(searchQuery) }
                        .font(.system(size: 13, weight: .bold))
                        .padding(.horizontal, 12).padding(.vertical, 6)
                        .background(Color.white.opacity(0.2), in: Capsule())
                        .buttonStyle(.plain)
                }
                .padding(.horizontal, 14).padding(.vertical, 10)
                .glassBackground(in: RoundedRectangle(cornerRadius: 16, style: .continuous))

                if !vm.extStatus.isEmpty {
                    Text(vm.extStatus)
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(Color(red: 0.70, green: 0.92, blue: 1.0))
                }

                if vm.extensions.isEmpty {
                    VStack(alignment: .leading, spacing: 6) {
                        Text("Chưa có extension nào được cài")
                            .font(.system(size: 15, weight: .semibold))
                        Text("Hỗ trợ gói .spotiflac-ext (manifest.json, index.js, icon.png) hoặc nhập link GitHub repo (owner/repo, URL repo, registry.json).")
                            .font(.footnote).opacity(0.65)
                    }
                    .padding(16)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .glassBackground(in: RoundedRectangle(cornerRadius: 20, style: .continuous))
                } else {
                    ForEach(vm.extensions, id: \.extId) { ext in
                        HStack(spacing: 12) {
                            VStack(alignment: .leading, spacing: 3) {
                                Text("\(ext.displayName) v\(ext.version)")
                                    .font(.system(size: 15, weight: .bold)).lineLimit(1)
                                Text(ext.descText.isEmpty ? (ext.author.isEmpty ? ext.extId : ext.author) : ext.descText)
                                    .font(.caption).opacity(0.65).lineLimit(2)
                            }
                            Spacer()
                            Toggle("", isOn: Binding(
                                get: { ext.enabled },
                                set: { vm.toggleExtensionEnabled(ext.extId, enabled: $0) }
                            ))
                            .labelsHidden().tint(.green)

                            Button { vm.removeExtension(ext.extId) } label: {
                                Image(systemName: "trash")
                                    .font(.system(size: 13, weight: .semibold))
                                    .foregroundStyle(.red.opacity(0.9))
                                    .padding(8)
                                    .background(Color.white.opacity(0.12), in: Circle())
                            }
                            .buttonStyle(.plain)
                        }
                        .padding(14)
                        .glassBackground(in: RoundedRectangle(cornerRadius: 18, style: .continuous))
                    }
                }

                if !vm.extSearchResults.isEmpty {
                    Text("Kết quả tìm kiếm (chạm để phát)")
                        .font(.system(size: 14, weight: .bold)).opacity(0.85)
                    ForEach(Array(vm.extSearchResults.enumerated()), id: \.offset) { _, tr in
                        Button { vm.playExtensionTrack(tr) } label: {
                            HStack {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(tr.title).font(.system(size: 15, weight: .bold)).lineLimit(1)
                                    Text(tr.artist).font(.system(size: 13)).opacity(0.7).lineLimit(1)
                                }
                                Spacer()
                                Text("Phát")
                                    .font(.system(size: 12, weight: .bold))
                                    .padding(.horizontal, 10).padding(.vertical, 5)
                                    .background(Color.white.opacity(0.2), in: Capsule())
                            }
                            .padding(14)
                            .glassBackground(in: RoundedRectangle(cornerRadius: 16, style: .continuous))
                        }
                        .buttonStyle(.plain)
                    }
                }
            }
            .padding(.horizontal, 20)
            .padding(.bottom, 140)
        }
        .fileImporter(isPresented: $showExtImporter, allowedContentTypes: extTypes, allowsMultipleSelection: false) { result in
            if case .success(let urls) = result, let first = urls.first {
                vm.importExtensionFile(url: first)
            }
        }
        .alert("Import từ GitHub", isPresented: $showGitHubAlert) {
            TextField("owner/repo hoặc URL GitHub / registry.json", text: $repoInput)
            Button("Import") {
                vm.importExtensionGitHub(repoInput)
                repoInput = ""
            }
            Button("Huỷ", role: .cancel) {}
        }
    }
}
