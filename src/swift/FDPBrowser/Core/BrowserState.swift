//
//  BrowserState.swift
//  FDP Browser
//
//  Browsing state of one window or tab: directory, listing, selection, back
//  history, inspector record and pending delete.  Every window and tab has
//  its own, so navigating in one leaves the others where they are.  What is
//  shared by all windows (libfdp client, tokens, transfers, log, MetaCat
//  session) stays in AppModel.
//

import Foundation
import Observation
import SwiftUI

@MainActor
@Observable
final class BrowserState {
    let app: AppModel

    var currentPath: String
    var entries: [FDPEntry] = []
    var selection = Set<FDPEntry.ID>()
    var listing = false
    var listError: String?
    var history: [String] = []
    /// Number of the latest navigation or refresh; only its result may change
    /// entries, listing or listError (results arrive in any order).
    private(set) var navigationID = 0

    // inspector
    var metacatRecord: Data?
    var metacatStatus = ""

    /// Paths waiting for the delete confirmation (toolbar Delete or the file
    /// context menu); empty when no confirmation is shown.
    var pendingDelete: [String] = []

    /// A new window or tab starts in `path` (the directory of the window it
    /// was opened from), else in storage.public_path.
    init(app: AppModel, path: String? = nil) {
        self.app = app
        currentPath = path ?? app.defaultPath
    }

    private var client: FDPClient? { app.client }

    var selectedEntries: [FDPEntry] { entries.filter { selection.contains($0.id) } }
    var singleSelection: FDPEntry? { selectedEntries.count == 1 ? selectedEntries.first : nil }

    // MARK: navigation

    func navigate(_ path: String, recordHistory: Bool = true) {
        guard let client else { return }
        let id = beginNavigation(path, recordHistory: recordHistory)
        Task.detached {
            do {
                let list = try client.list(path)
                await MainActor.run { self.finishNavigation(id, path: path, entries: list, error: nil) }
            } catch {
                let message = error.localizedDescription
                await MainActor.run { self.finishNavigation(id, path: path, entries: [], error: message) }
            }
        }
    }

    /// The state change of a navigation; returns its number for finishNavigation.
    @discardableResult
    func beginNavigation(_ path: String, recordHistory: Bool = true) -> Int {
        if recordHistory, path != currentPath { history.append(currentPath) }
        currentPath = path
        listing = true
        listError = nil
        selection.removeAll()
        metacatRecord = nil
        navigationID += 1
        app.browserMoved(self)
        return navigationID
    }

    /// Apply a listing result, unless a newer navigation or refresh started
    /// since (also for the same path).  Failures are always logged.
    func finishNavigation(_ id: Int, path: String, entries list: [FDPEntry], error: String?) {
        if let error { app.append("list \(path): \(error)") }
        guard id == navigationID else { return }
        if let error {
            entries = []
            listError = error
        } else {
            entries = list.sorted { ($0.isDirectory ? 0 : 1, $0.name) < ($1.isDirectory ? 0 : 1, $1.name) }
        }
        listing = false
    }

    func goUp() {
        let parent = (currentPath as NSString).deletingLastPathComponent
        navigate(parent.isEmpty ? "/" : parent)
    }

    func goBack() {
        guard let p = history.popLast() else { return }
        navigate(p, recordHistory: false)
    }

    func refresh() { navigate(currentPath, recordHistory: false) }

    // MARK: inspector

    func inspectSelection() {
        metacatRecord = nil
        guard let client, let e = singleSelection, !e.isDirectory else {
            metacatStatus = ""
            return
        }
        metacatStatus = "querying MetaCat ..."
        let path = e.path
        Task.detached {
            do {
                let data = try client.metacat("find_by_path", ["path": path])
                let arr = (try? JSONSerialization.jsonObject(with: data)) as? [Any] ?? []
                await MainActor.run {
                    guard self.singleSelection?.path == path else { return }
                    self.metacatRecord = arr.isEmpty ? nil : data
                    self.metacatStatus = arr.isEmpty ? "not declared in MetaCat" : ""
                }
            } catch {
                await MainActor.run { self.metacatStatus = error.localizedDescription }
            }
        }
    }

    // MARK: transfers (shared list in AppModel; this window refreshes when done)

    func download(_ paths: [String], to dir: URL) {
        app.startTransfer(Transfer(kind: .get, sources: paths, destination: dir.path + "/"),
                          options: FDPTransferOptions(recursive: true, skip_existing: true)) { [weak self] in
            self?.refresh()
        }
    }

    func upload(_ files: [URL], to remoteDir: String, replace: Bool) {
        app.startTransfer(Transfer(kind: .put, sources: files.map(\.path), destination: remoteDir + "/"),
                          options: FDPTransferOptions(recursive: true, skip_existing: !replace, replace: replace)) { [weak self] in
            self?.refresh()
        }
    }

    // MARK: remote operations

    func makeFolder(named name: String) {
        guard let client, !name.isEmpty else { return }
        let path = currentPath + "/" + name
        Task.detached {
            do {
                try client.mkdir(path)
                await MainActor.run { self.app.append("created \(path)"); self.refresh() }
            } catch {
                await MainActor.run { self.app.append("mkdir \(path): \(error.localizedDescription)") }
            }
        }
    }

    /// Ask for confirmation before deleting paths (directories recursively).
    func requestDelete(_ paths: [String]) {
        pendingDelete = paths
    }

    /// Delete what requestDelete() asked for, after the user confirmed.
    func deletePending() {
        let paths = pendingDelete
        pendingDelete = []
        delete(paths)
    }

    func delete(_ paths: [String]) {
        guard let client, !paths.isEmpty else { return }
        Task.detached {
            for p in paths {
                do {
                    let r = try client.remove(p, recursive: true)
                    await MainActor.run { self.app.append("deleted \(p): \(r.done) item(s), \(r.failed) failed") }
                } catch {
                    await MainActor.run { self.app.append("delete \(p): \(error.localizedDescription)") }
                }
            }
            await MainActor.run { self.refresh() }
        }
    }
}

// MARK: - per-window plumbing

/// The browser of the focused window, for menu commands (Refresh, Enclosing Folder).
struct FocusedBrowserKey: FocusedValueKey {
    typealias Value = BrowserState
}

extension FocusedValues {
    var browser: BrowserState? {
        get { self[FocusedBrowserKey.self] }
        set { self[FocusedBrowserKey.self] = newValue }
    }
}

/// One browser window or tab: owns its BrowserState and tells AppModel when
/// it becomes the key window (Diagnostics uses that window's directory).
struct BrowserWindow: View {
    let app: AppModel
    @State private var browser: BrowserState
    @Environment(\.controlActiveState) private var activeState

    init(app: AppModel) {
        self.app = app
        _browser = State(initialValue: BrowserState(app: app, path: app.activeBrowser?.currentPath))
    }

    var body: some View {
        ContentView()
            .environment(app)
            .environment(browser)
            .focusedSceneValue(\.browser, browser)
            .onAppear { app.register(browser) }
            .onChange(of: activeState, initial: true) { _, state in
                if state == .key { app.activate(browser) }
            }
    }
}

struct BrowserCommands: Commands {
    @FocusedValue(\.browser) private var browser

    var body: some Commands {
        CommandGroup(after: .newItem) {
            Button("Refresh") { browser?.refresh() }
                .keyboardShortcut("r")
                .disabled(browser == nil)
            Button("Enclosing Folder") { browser?.goUp() }
                .keyboardShortcut(.upArrow, modifiers: .command)
                .disabled(browser == nil)
        }
    }
}
