import SwiftUI

struct ExtensionsView: View {
    @ObservedObject var vm: PlayerViewModel
    @State private var searchQuery = ""

    var body: some View {
        ScrollView(showsIndicators: false) {
            VStack(alignment: .leading, spacing: 14) {
                HStack {
                    Text("Tìm kiếm trực tuyến")
                        .font(.title2.bold())
                    Spacer()
                    if vm.extBusy {
                        ProgressView().tint(vm.accentColor)
                    }
                }

                HStack(spacing: 8) {
                    Image(systemName: "magnifyingglass")
                        .opacity(0.6)
                    TextField("Tìm tên bài hát, nghệ sĩ...", text: $searchQuery)
                        .textFieldStyle(.plain)
                        .submitLabel(.search)
                        .onSubmit { vm.searchExtensions(searchQuery) }
                    Button("Tìm") { vm.searchExtensions(searchQuery) }
                        .font(.system(size: 13, weight: .bold))
                        .padding(.horizontal, 12).padding(.vertical, 6)
                        .background(vm.accentColor.opacity(0.24), in: Capsule())
                        .buttonStyle(.plain)
                }
                .padding(.horizontal, 14).padding(.vertical, 10)
                .glassBackground(in: RoundedRectangle(cornerRadius: 16, style: .continuous))

                HStack(spacing: 8) {
                    Button { vm.setYtMusicDirectEnabled(!vm.ytMusicDirectEnabled) } label: {
                        Text("YouTube Music")
                            .font(.system(size: 12, weight: .semibold))
                            .padding(.horizontal, 12).padding(.vertical, 6)
                            .background(vm.ytMusicDirectEnabled ? vm.accentColor : Color.primary.opacity(0.12), in: Capsule())
                            .foregroundStyle(vm.ytMusicDirectEnabled ? Color.white : Color.primary)
                    }
                    .buttonStyle(.plain)
                    Button { vm.setExtSearchEnabled(!vm.extSearchEnabled) } label: {
                        Text("Extension")
                            .font(.system(size: 12, weight: .semibold))
                            .padding(.horizontal, 12).padding(.vertical, 6)
                            .background(vm.extSearchEnabled ? vm.accentColor : Color.primary.opacity(0.12), in: Capsule())
                            .foregroundStyle(vm.extSearchEnabled ? Color.white : Color.primary)
                    }
                    .buttonStyle(.plain)
                    Spacer()
                }

                if !vm.extStatus.isEmpty {
                    Text(vm.extStatus)
                        .font(.system(size: 12.5, weight: .semibold))
                        .foregroundStyle(Color(red: 0.70, green: 0.92, blue: 1.0))
                }

                if !vm.ytMusicDirectEnabled && (!vm.extSearchEnabled || !vm.extensions.contains(where: { $0.enabled })) {
                    VStack(alignment: .leading, spacing: 6) {
                        Text("Chưa có tiện ích tìm kiếm nào đang bật")
                            .font(.system(size: 15, weight: .semibold))
                        Text("Vào Cài đặt → Tiện ích và nhấn nút \"+\" để thêm gói .spotiflac-ext hoặc import từ GitHub Repo.")
                            .font(.footnote).opacity(0.65)
                    }
                    .padding(16)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .glassBackground(in: RoundedRectangle(cornerRadius: 20, style: .continuous))
                }

                if !vm.extSearchResults.isEmpty {
                    Text("Kết quả (\(vm.extSearchResults.count)) — chạm để phát")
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
                                    .background(vm.accentColor.opacity(0.24), in: Capsule())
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
    }
}
