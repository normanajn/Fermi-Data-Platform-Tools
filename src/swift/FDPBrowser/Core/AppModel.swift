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

    // browser windows: each window/tab has its own BrowserState
    /// Start directory of the first window (storage.public_path).
    var defaultPath = "/amsc/public"
    /// The browser of the key window, or the last one that was key.
    @ObservationIgnored weak var activeBrowser: BrowserState?
    /// Its directory (observed by Diagnostics).
    var activePath = "/amsc/public"
    @ObservationIgnored private let browsers = NSHashTable<BrowserState>.weakObjects()
    /// --path / --select / --screenshot apply to the first window only.
    var launchArgumentsUsed = false

    // transfers, tokens, log
    var transfers: [Transfer] = []
    var roles: [FDPRoleStatus] = []
    var tokens: [FDPTokenInfo] = []          // discovered on disk, sorted by role, best first
    var renewing = Set<String>()             // roles with an htgettoken run in progress
    var tokenTips: [String: String] = [:]    // path -> "read: ... / write: ..." tooltip, filled on hover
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
        if let base = try? client?.config("storage.public_path") { defaultPath = base; activePath = base }
        client?.onTokenOutput = { [weak self] line in
            Task { @MainActor in self?.tokenOutput(line) }
        }
        // Rescan the token files periodically, so tokens obtained outside the
        // app (htgettoken in a terminal) appear without a manual refresh.
        Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: .seconds(15))
                guard let self else { return }
                self.refreshRoles()
            }
        }
    }

    // MARK: browser windows

    func register(_ browser: BrowserState) {
        browsers.add(browser)
        if activeBrowser == nil { activate(browser) }
    }

    func activate(_ browser: BrowserState) {
        activeBrowser = browser
        activePath = browser.currentPath
    }

    /// Called when a browser changes directory.
    func browserMoved(_ browser: BrowserState) {
        if activeBrowser === browser { activePath = browser.currentPath }
    }

    /// Relist every open window (after the configuration changed).
    func refreshAllBrowsers() {
        for b in browsers.allObjects { b.refresh() }
    }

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

    // MARK: transfers

    /// Run a transfer on the shared list; onFinish runs on the main actor when
    /// it ends (the window that started it refreshes its listing).
    func startTransfer(_ t: Transfer, options: FDPTransferOptions, onFinish: (@MainActor () -> Void)? = nil) {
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
                onFinish?()
                self.refreshRoles()
            }
        }
    }

    // MARK: tokens

    func refreshRoles() {
        guard let client else { return }
        Task.detached {
            let r = (try? client.roles()) ?? []
            let t = (try? client.tokens()) ?? []
            let session = (try? client.metacat("session")).flatMap { try? JSONSerialization.jsonObject(with: $0) as? [String: Any] }
            await MainActor.run {
                self.roles = r
                if t != self.tokens { self.tokenTips.removeAll() }
                self.tokens = t
                if let s = session, let user = s["user"] as? String, let left = s["seconds_left"] as? Int64 {
                    self.metacatSession = left > 0 ? "\(user) (\(Fmt.duration(left)))" : "\(user) (expired)"
                } else {
                    self.metacatSession = "not logged in"
                }
            }
        }
    }

    /// One row per token identity (ISSUER:ROLE) for the sidebar: every
    /// (issuer, role) with a token on disk (best token first) plus the
    /// roles-map entries without one.  amsc:novaread and nova:novaread are
    /// separate rows - different issuers, different tokens.
    struct TokenRow {
        var ref: String          // "amsc:novaread"; fetch/renew key
        var role: String         // "novaread" or "(default)"
        var issuer: String       // "amsc"; "?" when a token's issuer is unknown
        var token: FDPTokenInfo?
        var files: [String]
        var uses: [String]       // "nova read", ... from the roles map
    }

    var tokenRows: [TokenRow] {
        var rows: [String: TokenRow] = [:]
        for t in tokens {
            let role = (t.role ?? "").isEmpty ? "(default)" : t.role!
            let issuer = (t.issuer_alias ?? "").isEmpty ? "?" : t.issuer_alias!
            let ref = (t.ref ?? "").isEmpty ? role : t.ref!
            var r = rows[ref] ?? TokenRow(ref: ref, role: role, issuer: issuer, token: nil, files: [], uses: [])
            if r.token == nil { r.token = t }
            r.files.append(t.source)
            rows[ref] = r
        }
        for p in roles {
            let issuer = p.issuer ?? ""
            for (role, ref, what) in [(p.read, p.read_ref ?? p.read, "read"), (p.write, p.write_ref ?? p.write, "write")] {
                var r = rows[ref] ?? TokenRow(ref: ref, role: role, issuer: issuer, token: nil, files: [], uses: [])
                r.uses.append("\(p.project) \(what)")
                rows[ref] = r
            }
        }
        return rows.keys.sorted().map { rows[$0]! }
    }

    /// Projects of the roles map plus those named by token storage scopes
    /// (storage.read:/amsc/novaend -> novaend).
    var projects: [String] {
        let base = (try? client?.config("storage.base_path")) ?? "/amsc"
        var set = Set(roles.map(\.project))
        for t in tokens {
            for s in t.scopes where s.hasPrefix("storage.") {
                guard let colon = s.firstIndex(of: ":") else { continue }
                let path = String(s[s.index(after: colon)...])
                guard path.hasPrefix(base + "/") else { continue }
                let first = path.dropFirst(base.count + 1).split(separator: "/").first.map(String.init) ?? ""
                if !first.isEmpty, first != "public" { set.insert(first) }
            }
        }
        return set.sorted()
    }

    /// Tooltip naming the token that reads and writes of path would use.
    /// Computed off the main thread on first hover (local files only, no
    /// htgettoken); cleared when the set of tokens on disk changes.
    func loadTokenTip(_ path: String) {
        guard let client, tokenTips[path] == nil else { return }
        tokenTips[path] = "token: ..."
        Task.detached {
            func line(_ write: Bool) -> String {
                do {
                    return try client.tokenFor(path, write: write).summary
                } catch {
                    return error.localizedDescription
                }
            }
            let tip = "\(path)\nread: \(line(false))\nwrite: \(line(true))"
            await MainActor.run { self.tokenTips[path] = tip }
        }
    }

    func fetchToken(_ role: String, force: Bool = false) {
        guard let client, !renewing.contains(role) else { return }
        renewing.insert(role)
        append("\(force ? "renewing" : "getting") token for \(role) ...")
        Task.detached {
            do {
                let t = try client.getToken(role, force: force)
                await MainActor.run {
                    self.append("token for \(role): \(Fmt.duration(t.seconds_left)) left (\(t.source))")
                    self.loginURL = nil
                    self.renewing.remove(role)
                    self.refreshRoles()
                }
            } catch {
                await MainActor.run {
                    self.append("token for \(role) failed: \(error.localizedDescription)")
                    self.renewing.remove(role)
                    self.refreshRoles()
                }
            }
        }
    }

    /// Remove libfdp's cached token for ref (ISSUER:ROLE, or a bare role).
    /// Token files of other tools for the same issuer and role are left
    /// alone and named in the log, since they keep the row in the sidebar.
    func clearToken(_ role: String) {
        guard let client, !renewing.contains(role) else { return }
        Task.detached {
            do {
                try client.destroyToken(role)
                let left = ((try? client.tokens()) ?? []).filter { ($0.ref ?? $0.role) == role }.map(\.source)
                await MainActor.run {
                    self.append(left.isEmpty ? "cleared token for \(role)"
                                             : "cleared libfdp's token for \(role); not managed by libfdp, still present: "
                                               + left.joined(separator: ", "))
                    self.refreshRoles()
                }
            } catch {
                await MainActor.run { self.append("clear token for \(role): \(error.localizedDescription)") }
            }
        }
    }

    /// Renew the token of every role that has one on disk.  htgettoken runs
    /// are serialised inside libfdp, so this runs them one after another.
    func renewAllTokens() {
        // Renew under the issuer each token came from (ISSUER:ROLE).
        let rolesOnDisk = Set(tokens.compactMap { ($0.role ?? "").isEmpty ? nil : ($0.ref ?? $0.role) })
        if rolesOnDisk.isEmpty { append("no tokens on disk to renew") }
        for r in rolesOnDisk.sorted() { fetchToken(r, force: true) }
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
