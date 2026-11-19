//
//  ContentView.swift
//  FDP Browser
//

import AppKit
import SwiftUI
import UniformTypeIdentifiers

struct ContentView: View {
    @Environment(AppModel.self) private var model
    @Environment(BrowserState.self) private var browser
    @Environment(\.openWindow) private var openWindow
    @State private var showInspector = true
    @State private var pathText = ""
    @State private var newFolder = false
    @State private var folderName = ""
    @State private var declaring = false
    @State private var uploadReplace = false

    var body: some View {
        NavigationSplitView {
            SidebarView()
        } detail: {
            VSplitView {
                VStack(spacing: 0) {
                    HStack {
                        Image(systemName: "externaldrive.connected.to.line.below").foregroundStyle(.secondary)
                        TextField("FDP path or URL", text: $pathText)
                            .textFieldStyle(.roundedBorder)
                            .onSubmit { browser.navigate(pathText) }
                            .onHover { if $0 { model.loadTokenTip(browser.currentPath) } }
                            .help(model.tokenTips[browser.currentPath] ?? "")
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 6)
                    FileListView()
                }
                .frame(minHeight: 240)
                BottomPanel()
                    .frame(minHeight: 140, idealHeight: 220)
            }
            .inspector(isPresented: $showInspector) {
                InspectorView().inspectorColumnWidth(min: 260, ideal: 340, max: 600)
            }
        }
        .toolbar {
            ToolbarItemGroup(placement: .navigation) {
                Button { browser.goBack() } label: { Label("Back", systemImage: "chevron.left") }
                    .disabled(browser.history.isEmpty)
                Button { browser.goUp() } label: { Label("Up", systemImage: "arrow.up") }
            }
            ToolbarItemGroup {
                Button { browser.refresh() } label: { Label("Refresh", systemImage: "arrow.clockwise") }
                Button { chooseDownloadFolder() } label: { Label("Download", systemImage: "arrow.down.circle") }
                    .disabled(browser.selection.isEmpty)
                Button { chooseUploadFiles() } label: { Label("Upload", systemImage: "arrow.up.circle") }
                Button { newFolder = true } label: { Label("New Folder", systemImage: "folder.badge.plus") }
                Button(role: .destructive) { browser.requestDelete(browser.selectedEntries.map(\.path)) } label: { Label("Delete", systemImage: "trash") }
                    .disabled(browser.selection.isEmpty)
                Button { declaring = true } label: { Label("Declare", systemImage: "tag") }
                    .disabled(browser.selection.isEmpty)
                Button { openWindow(id: "metacat") } label: { Label("MetaCat", systemImage: "list.bullet.rectangle") }
                TokenMenu()
                Button { showInspector.toggle() } label: { Label("Inspector", systemImage: "sidebar.right") }
            }
        }
        .navigationTitle(browser.currentPath)
        .onAppear {
            // Launch arguments apply to the first window only, not to every
            // new window or tab.
            let args = model.launchArgumentsUsed ? LaunchArguments([]) : LaunchArguments()
            model.launchArgumentsUsed = true
            if let p = args.path { browser.currentPath = p }
            pathText = browser.currentPath
            browser.navigate(browser.currentPath, recordHistory: false)
            model.refreshRoles()
            if let name = args.select {
                DispatchQueue.main.asyncAfter(deadline: .now() + 3) {
                    if let e = browser.entries.first(where: { $0.name == name }) { browser.selection = [e.id] }
                }
            }
            if let file = args.screenshot {
                // Documentation/test aid: save this window as PNG and quit.
                DispatchQueue.main.asyncAfter(deadline: .now() + args.delay) {
                    if let w = NSApp.windows.first(where: { $0.isVisible && $0.title == browser.currentPath }),
                       let cg = CGWindowListCreateImage(.null, .optionIncludingWindow, CGWindowID(w.windowNumber),
                                                        [.boundsIgnoreFraming, .bestResolution]) {
                        let rep = NSBitmapImageRep(cgImage: cg)
                        try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: file))
                    }
                    NSApp.terminate(nil)
                }
            }
        }
        .onChange(of: browser.currentPath) { _, new in pathText = new }
        .onChange(of: browser.selection) { _, _ in browser.inspectSelection() }
        .alert("New folder in \(browser.currentPath)", isPresented: $newFolder) {
            TextField("Name", text: $folderName)
            Button("Create") { browser.makeFolder(named: folderName); folderName = "" }
            Button("Cancel", role: .cancel) {}
        }
        .confirmationDialog("Permanently delete \(browser.pendingDelete.count) item(s) from FDP, including directory contents?",
                            isPresented: Binding(get: { !browser.pendingDelete.isEmpty },
                                                 set: { if !$0 { browser.pendingDelete = [] } })) {
            Button("Delete", role: .destructive) { browser.deletePending() }
            Button("Cancel", role: .cancel) { browser.pendingDelete = [] }
        } message: {
            let names = browser.pendingDelete.map { ($0 as NSString).lastPathComponent }
            Text(names.prefix(8).joined(separator: "\n") + (names.count > 8 ? "\n... and \(names.count - 8) more" : ""))
        }
        .sheet(isPresented: $declaring) {
            DeclareView(paths: browser.selectedEntries.map(\.path)).environment(model)
        }
        .alert("Token login", isPresented: Binding(get: { model.loginURL != nil }, set: { if !$0 { model.loginURL = nil } })) {
            Button("Open Browser") { if let u = model.loginURL { NSWorkspace.shared.open(u) } }
            Button("Close", role: .cancel) {}
        } message: {
            Text("htgettoken needs a browser login:\n\(model.loginURL?.absoluteString ?? "")\n\nThe operation continues once you have logged in.")
        }
        .overlay {
            if let err = model.startupError {
                ContentUnavailableView("libfdp could not start", systemImage: "exclamationmark.triangle", description: Text(err))
            }
        }
    }

    private func chooseDownloadFolder() {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.canCreateDirectories = true
        panel.prompt = "Download Here"
        if panel.runModal() == .OK, let url = panel.url {
            browser.download(browser.selectedEntries.map(\.path), to: url)
        }
    }

    private func chooseUploadFiles() {
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = true
        panel.allowsMultipleSelection = true
        panel.prompt = "Upload to \(browser.currentPath)"
        let replace = NSButton(checkboxWithTitle: "Replace existing files (dCache does not overwrite)", target: nil, action: nil)
        panel.accessoryView = replace
        panel.isAccessoryViewDisclosed = true
        if panel.runModal() == .OK {
            browser.upload(panel.urls, to: browser.currentPath, replace: replace.state == .on)
        }
    }
}

/// Launch arguments: --path P, --select NAME, --screenshot FILE [--screenshot-delay S].
struct LaunchArguments {
    var path: String?, select: String?, screenshot: String?, delay: Double = 6

    init(_ argv: [String] = CommandLine.arguments) {
        func value(_ flag: String) -> String? {
            guard let i = argv.firstIndex(of: flag), i + 1 < argv.count else { return nil }
            return argv[i + 1]
        }
        path = value("--path")
        select = value("--select")
        screenshot = value("--screenshot")
        if let d = value("--screenshot-delay"), let v = Double(d) { delay = v }
    }
}

struct SidebarView: View {
    @Environment(AppModel.self) private var model
    @Environment(BrowserState.self) private var browser

    var body: some View {
        List {
            Section("Locations") {
                place("Public", "/amsc/public", "globe")
                place("FDP root", "/amsc", "externaldrive.connected.to.line.below")
            }
            Section("Projects") {
                ForEach(model.projects, id: \.self) { p in
                    place(p, "/amsc/\(p)", "folder")
                }
            }
            Section {
                ForEach(model.tokenRows, id: \.ref) { row in
                    tokenRow(row)
                }
            } header: {
                HStack {
                    Text("Tokens")
                    Spacer()
                    Button { model.refreshRoles() } label: { Image(systemName: "arrow.clockwise") }
                        .buttonStyle(.borderless)
                        .help("Rescan token files (also every 15 s)")
                    Button { model.renewAllTokens() } label: { Image(systemName: "key.horizontal") }
                        .buttonStyle(.borderless)
                        .help("Renew every token on disk with htgettoken: newly issued tokens with the full lifetime")
                }
            }
            Section("MetaCat") {
                Label(model.metacatSession, systemImage: "person.badge.key")
                    .font(.caption)
            }
        }
        .listStyle(.sidebar)
        // Wide enough for "novaendwrite [amsc]  2h43m" and the project names.
        .navigationSplitViewColumnWidth(min: 240, ideal: 260, max: 420)
    }

    private func place(_ title: String, _ path: String, _ icon: String) -> some View {
        Button { browser.navigate(path) } label: { Label(title, systemImage: icon).lineLimit(1) }
            .buttonStyle(.plain)
            .foregroundStyle(browser.currentPath == path || browser.currentPath.hasPrefix(path + "/")
                             ? Color.accentColor : Color.primary)
            .onHover { if $0 { model.loadTokenTip(path) } }
            .help(model.tokenTips[path] ?? path)
    }

    private func tokenRow(_ row: AppModel.TokenRow) -> some View {
        let role = row.role, ref = row.ref, t = row.token, files = row.files
        let fetchable = role != "(default)" && row.issuer != "?"
        return HStack {
            Circle().fill(color(t)).frame(width: 8, height: 8)
            Text(role).font(.callout).lineLimit(1).layoutPriority(1)
            // The issuer as a badge: the same role name under another issuer
            // is a different token.
            Text(row.issuer)
                .font(.caption2.monospaced())
                .padding(.horizontal, 4)
                .background(RoundedRectangle(cornerRadius: 3).fill(Color.secondary.opacity(0.18)))
                .foregroundStyle(.secondary)
                .lineLimit(1)
            Spacer(minLength: 4)
            if model.renewing.contains(ref) {
                ProgressView().controlSize(.mini)
            } else {
                Text(t.map { $0.seconds_left > 0 ? Fmt.duration($0.seconds_left) : "expired" } ?? "none")
                    .font(.caption).foregroundStyle(.secondary)
            }
        }
        .contextMenu {
            if fetchable {
                Button("Get token for \(ref)") { model.fetchToken(ref) }
                Button("Renew token for \(ref)") { model.fetchToken(ref, force: true) }
            }
            if let t {
                Button("Copy token file path") {
                    NSPasteboard.general.clearContents()
                    NSPasteboard.general.setString(t.source, forType: .string)
                }
                if fetchable {
                    Button("Clear token for \(ref)") { model.clearToken(ref) }
                }
            }
            Divider()
            Button("Renew all tokens") { model.renewAllTokens() }
            Button("Rescan tokens") { model.refreshRoles() }
        }
        .help(tokenHelp(row) + (t.map { tok in
            let storage = tok.scopes.filter { $0.hasPrefix("storage.") }.joined(separator: "\n")
            return "\n\n\(storage)\n\nfile: \(files.joined(separator: "\nfile: "))"
        } ?? "\n\nno cached token - right-click to get one"))
    }

    private func tokenHelp(_ row: AppModel.TokenRow) -> String {
        let who = row.issuer == "?" ? "issuer unknown" : "issuer \(row.issuer) (htgettoken -i \(row.issuer) -r \(row.role))"
        let used = row.uses.isEmpty ? "not in the roles map" : "roles map: " + row.uses.joined(separator: ", ")
        return "\(row.ref)\n\(who)\n\(used)"
    }

    private func color(_ t: FDPTokenInfo?) -> Color {
        guard let t else { return .gray }
        return t.seconds_left <= 0 ? .red : (t.seconds_left < 600 ? .orange : .green)
    }
}

struct TokenMenu: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        Menu {
            ForEach(model.tokenRows.filter { $0.role != "(default)" && $0.issuer != "?" }.map(\.ref), id: \.self) { ref in
                Button("Get token: \(ref)") { model.fetchToken(ref) }
            }
            Divider()
            Button("Renew all tokens") { model.renewAllTokens() }
            Button("Rescan tokens") { model.refreshRoles() }
            Divider()
            Button("MetaCat log in") { model.metacatLogin() }
        } label: {
            Label("Tokens", systemImage: "key")
        }
    }
}

struct FileListView: View {
    @Environment(AppModel.self) private var model
    @Environment(BrowserState.self) private var browser
    @State private var sortOrder = [KeyPathComparator(\FDPEntry.name)]
    @State private var dropTargeted = false

    var body: some View {
        @Bindable var browser = browser
        Table(browser.entries.sorted(using: sortOrder), selection: $browser.selection, sortOrder: $sortOrder) {
            TableColumn("Name", value: \.name) { e in
                Label(e.name, systemImage: e.isDirectory ? "folder.fill" : "doc")
                    .foregroundStyle(e.isDirectory ? Color.accentColor : Color.primary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .contentShape(Rectangle())
                    .onHover { if $0 { model.loadTokenTip(e.path) } }
                    .help(model.tokenTips[e.path] ?? "")
            }
            .width(min: 160, ideal: 300)
            TableColumn("Size", value: \.size) { e in Text(e.isDirectory ? "" : Fmt.size(e.size)).monospacedDigit() }
                .width(min: 60, ideal: 80)
            TableColumn("Modified", value: \.mtime) { e in
                Text(e.modified?.formatted(date: .numeric, time: .shortened) ?? "")
            }
            .width(min: 120, ideal: 150)
            TableColumn("adler32") { e in Text(e.checksums["adler32"] ?? "").font(.system(.body, design: .monospaced)) }
                .width(min: 80, ideal: 90)
        }
        .contextMenu(forSelectionType: FDPEntry.ID.self) { ids in
            if ids.count == 1, let e = browser.entries.first(where: { $0.id == ids.first }), e.isDirectory {
                Button("Open") { browser.navigate(e.path) }
            }
            Button("Copy URL") {
                NSPasteboard.general.clearContents()
                NSPasteboard.general.setString(ids.compactMap { id in model.client?.url(for: id) }.joined(separator: "\n"),
                                               forType: .string)
            }
            Button("Copy Path") {
                NSPasteboard.general.clearContents()
                NSPasteboard.general.setString(ids.joined(separator: "\n"), forType: .string)
            }
            if !ids.isEmpty {
                Divider()
                Button(ids.count == 1 ? "Delete..." : "Delete \(ids.count) Items...", role: .destructive) {
                    browser.requestDelete(ids.sorted())
                }
            }
        } primaryAction: { ids in
            if ids.count == 1, let e = browser.entries.first(where: { $0.id == ids.first }), e.isDirectory {
                browser.navigate(e.path)
            }
        }
        .overlay {
            if browser.listing {
                ProgressView("Listing \(browser.currentPath) ...")
            } else if let err = browser.listError {
                ContentUnavailableView("Cannot list \(browser.currentPath)", systemImage: "lock.trianglebadge.exclamationmark",
                                       description: Text(err))
            }
        }
        .border(dropTargeted ? Color.accentColor : Color.clear, width: 2)
        .onDrop(of: [.fileURL], isTargeted: $dropTargeted) { providers in
            Task {
                var urls: [URL] = []
                for p in providers {
                    if let item = try? await p.loadItem(forTypeIdentifier: UTType.fileURL.identifier),
                       let data = item as? Data, let url = URL(dataRepresentation: data, relativeTo: nil) {
                        urls.append(url)
                    }
                }
                await MainActor.run { if !urls.isEmpty { browser.upload(urls, to: browser.currentPath, replace: false) } }
            }
            return true
        }
    }
}

struct BottomPanel: View {
    @Environment(AppModel.self) private var model
    @State private var tab = 0

    var body: some View {
        VStack(spacing: 0) {
            Picker("", selection: $tab) {
                Text("Transfers (\(model.transfers.filter { $0.state == .running }.count))").tag(0)
                Text("Log").tag(1)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .padding(6)
            if tab == 0 { TransfersView() } else { LogView() }
        }
    }
}

struct TransfersView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        List(model.transfers) { t in
            HStack(alignment: .top) {
                Image(systemName: t.kind == .get ? "arrow.down.circle" : "arrow.up.circle")
                VStack(alignment: .leading, spacing: 2) {
                    Text(t.sources.count == 1 ? t.sources[0] : "\(t.sources.count) items").lineLimit(1)
                    Text("→ \(t.destination)").font(.caption).foregroundStyle(.secondary).lineLimit(1)
                    if t.state == .running {
                        ProgressView(value: t.fraction)
                        Text("\(Fmt.size(t.bytesDone)) of \(Fmt.size(t.bytesTotal))  \(t.fileCount > 1 ? "file \(t.fileIndex)/\(t.fileCount)  " : "")\(Fmt.size(Int64(t.rate)))/s")
                            .font(.caption).monospacedDigit()
                    } else {
                        Text("\(t.state.rawValue): \(t.message)").font(.caption)
                            .foregroundStyle(t.state == .failed ? .red : .secondary).lineLimit(3)
                    }
                }
                Spacer()
                if t.state == .running {
                    Button("Cancel") { t.cancelFlag.cancel() }
                }
            }
        }
        .overlay { if model.transfers.isEmpty { Text("No transfers").foregroundStyle(.secondary) } }
    }
}

struct LogView: View {
    @Environment(AppModel.self) private var model

    var body: some View {
        ScrollViewReader { proxy in
            List(Array(model.log.enumerated()), id: \.offset) { i, line in
                Text(line).font(.system(.caption, design: .monospaced)).textSelection(.enabled).id(i)
            }
            .onChange(of: model.log.count) { _, n in proxy.scrollTo(n - 1, anchor: .bottom) }
        }
    }
}
