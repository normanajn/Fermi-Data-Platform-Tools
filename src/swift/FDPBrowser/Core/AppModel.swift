//
//  AppModel.swift
//  FDP Browser
//
//  Observable application state.  libfdp calls run in detached tasks; results
//  are applied on the main actor.
//

import AppKit
import Foundation
import Observation

struct Transfer: Identifiable {
    enum Kind: String { case get, put }
    enum State: String { case running, done, failed, cancelled }
    let id = UUID()
    var kind: Kind
    var sources: [String]
    var destination: String
    var state: State = .running
    var bytesDone: Int64 = 0
    var bytesTotal: Int64 = 0
    var fileIndex = 0
    var fileCount = 0
    var message = ""
    var started = Date()
    var cancelFlag = CancelFlag()

    var fraction: Double { bytesTotal > 0 ? min(1, Double(bytesDone) / Double(bytesTotal)) : 0 }
    var rate: Double {
        let s = Date().timeIntervalSince(started)
        return s > 0.5 ? Double(bytesDone) / s : 0
    }
}

final class CancelFlag: @unchecked Sendable {
    private let lock = NSLock()
    private var value = false
    var isCancelled: Bool { lock.withLock { value } }
    func cancel() { lock.withLock { value = true } }
}

@MainActor
@Observable
final class AppModel {
    let client: FDPClient?
    var startupError: String?

    // storage browser
    var currentPath = "/amsc/public"
    var entries: [FDPEntry] = []
    var selection = Set<FDPEntry.ID>()
    var listing = false
    var listError: String?
    var history: [String] = []

    // inspector
    var metacatRecord: Data?
    var metacatStatus = ""

    // transfers, tokens, log
    var transfers: [Transfer] = []
    var roles: [FDPRoleStatus] = []
    var log: [String] = []
    var loginURL: URL?
    var metacatSession = ""

    init() {
        do {
            client = try FDPClient()
        } catch {
            client = nil
            startupError = error.localizedDescription
        }
        if let base = try? client?.config("storage.public_path") { currentPath = base }
        client?.onTokenOutput = { [weak self] line in
            Task { @MainActor in self?.tokenOutput(line) }
        }
    }

    var selectedEntries: [FDPEntry] { entries.filter { selection.contains($0.id) } }
    var singleSelection: FDPEntry? { selectedEntries.count == 1 ? selectedEntries.first : nil }

    func append(_ line: String) {
        let ts = Date().formatted(date: .omitted, time: .standard)
        log.append("\(ts)  \(line)")
        if log.count > 3000 { log.removeFirst(log.count - 3000) }
    }

    private func tokenOutput(_ line: String) {
        append("htgettoken: \(line)")
        if let r = line.range(of: #"https://\S+"#, options: .regularExpression),
           !line.contains("htvault"), let url = URL(string: String(line[r])) {
            loginURL = url
        }
    }

    // MARK: navigation

    func navigate(_ path: String, recordHistory: Bool = true) {
        guard let client else { return }
        if recordHistory, path != currentPath { history.append(currentPath) }
        currentPath = path
        listing = true
        listError = nil
        selection.removeAll()
        metacatRecord = nil
        Task.detached {
            do {
                let list = try client.list(path)
                await MainActor.run {
                    guard self.currentPath == path else { return }
                    self.entries = list.sorted { ($0.isDirectory ? 0 : 1, $0.name) < ($1.isDirectory ? 0 : 1, $1.name) }
                    self.listing = false
                }
            } catch {
                await MainActor.run {
                    self.entries = []
                    self.listing = false
                    self.listError = error.localizedDescription
                    self.append("list \(path): \(error.localizedDescription)")
                }
            }
        }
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

    // MARK: transfers

    func download(_ paths: [String], to dir: URL) {
        startTransfer(Transfer(kind: .get, sources: paths, destination: dir.path + "/"),
                      options: FDPTransferOptions(recursive: true, skip_existing: true))
    }

    func upload(_ files: [URL], to remoteDir: String, replace: Bool) {
        startTransfer(Transfer(kind: .put, sources: files.map(\.path), destination: remoteDir + "/"),
                      options: FDPTransferOptions(recursive: true, skip_existing: !replace, replace: replace))
    }

    private func startTransfer(_ t: Transfer, options: FDPTransferOptions) {
        guard let client else { return }
        var opts = options
        if let p = try? client.config("transfer.parallel"), let n = Int(p) { opts.parallel = n }
        transfers.insert(t, at: 0)
        let id = t.id, flag = t.cancelFlag, kind = t.kind, sources = t.sources, dest = t.destination
        append("\(kind.rawValue) \(sources.joined(separator: ", ")) -> \(dest)")
        Task.detached {
            var totals: [String: (Int64, Int64)] = [:]
            var last = Date.distantPast
            let lock = NSLock()
            let progress: (FDPProgress) -> Bool = { p in
                var update: (Int64, Int64)?
                lock.withLock {
                    totals[p.source] = (p.bytesDone, max(0, p.bytesTotal))
                    if Date().timeIntervalSince(last) > 0.2 || p.bytesDone == p.bytesTotal {
                        last = Date()
                        update = totals.values.reduce((0, 0)) { ($0.0 + $1.0, $0.1 + $1.1) }
                    }
                }
                if let (done, total) = update {
                    Task { @MainActor in
                        guard let i = self.transfers.firstIndex(where: { $0.id == id }) else { return }
                        self.transfers[i].bytesDone = done
                        self.transfers[i].bytesTotal = total
                        self.transfers[i].fileIndex = p.fileIndex
                        self.transfers[i].fileCount = p.fileCount
                    }
                }
                return !flag.isCancelled
            }
            let outcome: Result<FDPTransferResult, Error> = Result {
                kind == .get ? try client.get(sources, to: dest, options: opts, progress: progress)
                             : try client.put(sources, to: dest, options: opts, progress: progress)
            }
            await MainActor.run {
                guard let i = self.transfers.firstIndex(where: { $0.id == id }) else { return }
                switch outcome {
                case .success(let r):
                    let errors = r.items.filter { $0.status == "failed" }.map { "\($0.source): \($0.error ?? "")" }
                    self.transfers[i].state = flag.isCancelled ? .cancelled : (r.failed > 0 ? .failed : .done)
                    self.transfers[i].message = errors.isEmpty
                        ? "\(r.done) done, \(r.skipped) skipped, \(Fmt.size(r.bytes))" : errors.joined(separator: "\n")
                    if self.transfers[i].bytesTotal > 0 { self.transfers[i].bytesDone = self.transfers[i].bytesTotal }
                    errors.forEach { self.append("failed: \($0)") }
                case .failure(let e):
                    self.transfers[i].state = .failed
                    self.transfers[i].message = e.localizedDescription
                    self.append("\(kind.rawValue) failed: \(e.localizedDescription)")
                }
                self.refresh()
                self.refreshRoles()
            }
        }
    }

    // MARK: remote operations

    func makeFolder(named name: String) {
        guard let client, !name.isEmpty else { return }
        let path = currentPath + "/" + name
        Task.detached {
            do {
                try client.mkdir(path)
                await MainActor.run { self.append("created \(path)"); self.refresh() }
            } catch {
                await MainActor.run { self.append("mkdir \(path): \(error.localizedDescription)") }
            }
        }
    }

    func deleteSelection() {
        guard let client else { return }
        let paths = selectedEntries.map(\.path)
        Task.detached {
            for p in paths {
                do {
                    let r = try client.remove(p, recursive: true)
                    await MainActor.run { self.append("deleted \(p): \(r.done) item(s), \(r.failed) failed") }
                } catch {
                    await MainActor.run { self.append("delete \(p): \(error.localizedDescription)") }
                }
            }
            await MainActor.run { self.refresh() }
        }
    }

    // MARK: tokens

    func refreshRoles() {
        guard let client else { return }
        Task.detached {
            let r = (try? client.roles()) ?? []
            let session = (try? client.metacat("session")).flatMap { try? JSONSerialization.jsonObject(with: $0) as? [String: Any] }
            await MainActor.run {
                self.roles = r
                if let s = session, let user = s["user"] as? String, let left = s["seconds_left"] as? Int64 {
                    self.metacatSession = left > 0 ? "\(user) (\(Fmt.duration(left)))" : "\(user) (expired)"
                } else {
                    self.metacatSession = "not logged in"
                }
            }
        }
    }

    func fetchToken(_ role: String) {
        guard let client else { return }
        append("getting token for \(role) ...")
        Task.detached {
            do {
                let t = try client.getToken(role)
                await MainActor.run {
                    self.append("token for \(role): \(Fmt.duration(t.seconds_left)) left")
                    self.loginURL = nil
                    self.refreshRoles()
                }
            } catch {
                await MainActor.run { self.append("token for \(role) failed: \(error.localizedDescription)") }
            }
        }
    }

    func metacatLogin() {
        guard let client else { return }
        append("MetaCat login ...")
        Task.detached {
            do {
                _ = try client.metacat("login")
                await MainActor.run { self.append("MetaCat login ok"); self.refreshRoles() }
            } catch {
                await MainActor.run { self.append("MetaCat login failed: \(error.localizedDescription)") }
            }
        }
    }
}
