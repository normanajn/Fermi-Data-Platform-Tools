//
//  LibFDP.swift
//  FDP Browser
//
//  Swift wrapper over the libfdp C ABI (src/include/fdp/fdp_c.h).
//
//  * Every char* returned by libfdp is copied into a Swift String and released
//    with fdp_free before returning.
//  * FDPClient is safe to use from several threads at once (libfdp's
//    contract); calls block, so run them off the main actor (Task.detached).
//  * Progress and htgettoken output callbacks arrive on libfdp worker threads.
//

import Foundation

// MARK: - Errors

struct FDPError: Error, LocalizedError, Equatable {
    enum Code: Int32 {
        case generic = 1, usage, config, auth, notFound, exists, network, server, checksum, cancelled, unsupported, partial
    }
    let code: Code
    let message: String

    init(code raw: Int32, message: String) {
        self.code = Code(rawValue: raw) ?? .generic
        self.message = message
    }

    var errorDescription: String? { message }
}

// MARK: - Models (JSON shapes produced by libfdp)

struct FDPEntry: Codable, Identifiable, Hashable {
    var path: String
    var name: String
    var type: String
    var size: Int64
    var mtime: Int64
    var checksums: [String: String]
    var id: String { path }
    var isDirectory: Bool { type == "dir" }
    var modified: Date? { mtime > 0 ? Date(timeIntervalSince1970: TimeInterval(mtime)) : nil }
}

struct FDPTransferItem: Codable, Hashable {
    var source: String
    var destination: String
    var bytes: Int64
    var status: String
    var checksum: String?
    var error: String?
    var seconds: Double
}

struct FDPTransferResult: Codable {
    var items: [FDPTransferItem]
    var done: Int
    var skipped: Int
    var failed: Int
    var bytes: Int64
}

struct FDPTokenInfo: Codable, Hashable {
    var source: String
    var role: String?
    var issuer_alias: String?        // htgettoken -i name (amsc); nil when unknown
    var ref: String?                 // "ISSUER:ROLE" (bare role when the issuer is unknown)
    var sub: String
    var iss: String
    var scopes: [String]
    var groups: [String]
    var exp: Int64
    var seconds_left: Int64
}

/// Token an operation on a path would use (TokenManager::choose).
struct FDPTokenChoice: Codable {
    var role: String                 // role asked for by the roles map / forced role ("" = anonymous)
    var issuer: String?              // its issuer (htgettoken -i)
    var ref: String?                 // "ISSUER:ROLE"
    var reason: String               // anonymous override forced mapped scope cached fetch missing
    var covers: Bool
    var token: FDPTokenInfo?
    var summary: String              // one line from libfdp (TokenChoice::summary)
}

struct FDPRoleStatus: Codable, Identifiable {
    var project: String
    var read: String
    var write: String
    var issuer: String?              // htgettoken -i of both roles
    var read_ref: String?            // "ISSUER:ROLE"
    var write_ref: String?
    var read_token: FDPTokenInfo?
    var write_token: FDPTokenInfo?
    var id: String { project }
}

struct FDPCheck: Codable, Identifiable {
    var name: String
    var status: String
    var detail: String
    var seconds: Double
    var id: String { name }
}

struct FDPTransferOptions: Encodable {
    var recursive = false
    var skip_existing = false
    var replace = false
    var resume = false
    var verify_checksum = true
    var dry_run = false
    var make_parents = true
    var parallel = 4
}

struct FDPProgress {
    var source: String
    var destination: String
    var bytesDone: Int64
    var bytesTotal: Int64
    var fileIndex: Int
    var fileCount: Int
}

// MARK: - Client

final class FDPClient: @unchecked Sendable {
    private let handle: OpaquePointer
    private let outputBox: OutputBox

    /// htgettoken output lines (login URLs).  Called on a libfdp thread.
    var onTokenOutput: ((String) -> Void)? {
        get { outputBox.handler }
        set { outputBox.handler = newValue }
    }

    static var version: String { String(cString: fdp_version()) }

    init(configPath: String? = nil, envFile: String? = nil) throws {
        var err: UnsafeMutablePointer<CChar>?
        guard let h = fdp_client_new(configPath, envFile, &err) else {
            throw FDPError(code: FDPError.Code.config.rawValue, message: FDPClient.take(err) ?? "cannot create client")
        }
        handle = h
        outputBox = OutputBox()
        // GUI: never prompt on a terminal; htgettoken prints the device URL.
        fdp_set_login_mode(handle, 1, 1)
        let ctx = Unmanaged.passUnretained(outputBox).toOpaque()
        fdp_set_output_callback(handle, { user, line in
            guard let user, let line else { return }
            let box = Unmanaged<OutputBox>.fromOpaque(user).takeUnretainedValue()
            box.handler?(String(cString: line))
        }, ctx)
    }

    deinit {
        fdp_set_output_callback(handle, nil, nil)
        fdp_client_free(handle)
    }

    // MARK: config

    func config(_ key: String) throws -> String {
        try call { out, err in fdp_config_get(handle, key, out, err) }
    }

    func setConfig(_ key: String, _ value: String) throws {
        try check { err in fdp_config_set(handle, key, value, err) }
    }

    func configYAML() throws -> String {
        try call { out, err in fdp_config_yaml(handle, out, err) }
    }

    func saveConfig(to path: String? = nil) throws {
        try check { err in fdp_config_save(handle, path, err) }
    }

    // MARK: storage

    func list(_ path: String, recursive: Bool = false) throws -> [FDPEntry] {
        try decode(call { out, err in fdp_list(handle, path, recursive ? 1 : 0, out, err) })
    }

    func stat(_ path: String, checksum: Bool = false) throws -> FDPEntry {
        try decode(call { out, err in fdp_stat(handle, path, checksum ? 1 : 0, out, err) })
    }

    func mkdir(_ path: String, parents: Bool = true) throws {
        try check { err in fdp_mkdir(handle, path, parents ? 1 : 0, err) }
    }

    func remove(_ path: String, recursive: Bool) throws -> FDPTransferResult {
        try decode(call(partialOK: true) { out, err in fdp_remove(handle, path, recursive ? 1 : 0, 0, out, err) })
    }

    func get(_ sources: [String], to dest: String, options: FDPTransferOptions = .init(),
             progress: ((FDPProgress) -> Bool)? = nil) throws -> FDPTransferResult {
        try transfer(sources, dest, options, progress) { h, srcs, n, d, opts, cb, ctx, out, err in
            fdp_get(h, srcs, n, d, opts, cb, ctx, out, err)
        }
    }

    func put(_ sources: [String], to dest: String, options: FDPTransferOptions = .init(),
             progress: ((FDPProgress) -> Bool)? = nil) throws -> FDPTransferResult {
        try transfer(sources, dest, options, progress) { h, srcs, n, d, opts, cb, ctx, out, err in
            fdp_put(h, srcs, n, d, opts, cb, ctx, out, err)
        }
    }

    func url(for path: String) -> String {
        let base = (try? config("endpoints.webdav")) ?? "https://amsc.fnal.gov:2880"
        let encoded = path.addingPercentEncoding(withAllowedCharacters: .urlPathAllowed) ?? path
        return base + encoded
    }

    // MARK: tokens

    func roleFor(_ path: String, write: Bool) throws -> String {
        try call { out, err in fdp_role_for(handle, path, write ? 1 : 0, out, err) }
    }

    /// Token that would be used for path, without running htgettoken.
    func tokenFor(_ path: String, write: Bool) throws -> FDPTokenChoice {
        try decode(call { out, err in fdp_token_for(handle, path, write ? 1 : 0, out, err) })
    }

    func roles() throws -> [FDPRoleStatus] {
        try decode(call { out, err in fdp_roles(handle, out, err) })
    }

    /// Every token on disk (fdp_bt_* files, htgettoken's bt_u<uid>, $BEARER_TOKEN_FILE).
    func tokens() throws -> [FDPTokenInfo] {
        try decode(call { out, err in fdp_tokens(handle, out, err) })
    }

    func tokenStatus(_ role: String) throws -> FDPTokenInfo? {
        let s = try call { out, err in fdp_token_status(handle, role, out, err) }
        return s == "null" ? nil : try decode(s)
    }

    /// Delete libfdp's own cached token file for role (fdp_bt_u<uid>_<issuer>_<role>).
    /// Files written by other tools (plain htgettoken output, $BEARER_TOKEN_FILE)
    /// are not touched.
    func destroyToken(_ role: String) throws {
        try check { err in fdp_token_destroy(handle, role, err) }
    }

    @discardableResult
    func getToken(_ role: String, force: Bool = false) throws -> FDPTokenInfo {
        try decode(call { out, err in fdp_token_get(handle, role, force ? 1 : 0, out, err) })
    }

    func diagnostics(path: String = "") throws -> [FDPCheck] {
        try decode(call { out, err in fdp_diagnostics(handle, path, out, err) })
    }

    // MARK: MetaCat / Globus (JSON in, JSON out)

    func metacat(_ op: String, _ args: [String: Any] = [:]) throws -> Data {
        let a = String(data: try JSONSerialization.data(withJSONObject: args), encoding: .utf8) ?? "{}"
        return Data(try call { out, err in fdp_metacat(handle, op, a, out, err) }.utf8)
    }

    func globus(_ op: String, _ args: [String: Any] = [:]) throws -> Data {
        let a = String(data: try JSONSerialization.data(withJSONObject: args), encoding: .utf8) ?? "{}"
        return Data(try call { out, err in fdp_globus(handle, op, a, out, err) }.utf8)
    }

    // MARK: - plumbing

    private final class OutputBox {
        var handler: ((String) -> Void)?
    }

    private final class ProgressBox {
        let fn: (FDPProgress) -> Bool
        init(_ fn: @escaping (FDPProgress) -> Bool) { self.fn = fn }
    }

    private typealias TransferFn = (OpaquePointer, UnsafePointer<UnsafePointer<CChar>?>?, Int, String, String,
                                    fdp_progress_fn?, UnsafeMutableRawPointer?,
                                    UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>,
                                    UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>) -> Int32

    private func transfer(_ sources: [String], _ dest: String, _ options: FDPTransferOptions,
                          _ progress: ((FDPProgress) -> Bool)?, _ fn: TransferFn) throws -> FDPTransferResult {
        let opts = String(data: try JSONEncoder().encode(options), encoding: .utf8) ?? "{}"
        let box = progress.map(ProgressBox.init)
        let ctx = box.map { Unmanaged.passUnretained($0).toOpaque() }
        let cb: fdp_progress_fn? = box == nil ? nil : { user, src, dst, done, total, idx, count in
            guard let user else { return 1 }
            let b = Unmanaged<ProgressBox>.fromOpaque(user).takeUnretainedValue()
            let p = FDPProgress(source: src.map { String(cString: $0) } ?? "",
                                destination: dst.map { String(cString: $0) } ?? "",
                                bytesDone: done, bytesTotal: total, fileIndex: Int(idx), fileCount: Int(count))
            return b.fn(p) ? 1 : 0
        }
        let cstrings = sources.map { strdup($0) }
        defer { cstrings.forEach { free($0) } }
        let ptrs: [UnsafePointer<CChar>?] = cstrings.map { UnsafePointer($0) }
        let json: String = try withExtendedLifetime(box) {
            try ptrs.withUnsafeBufferPointer { buf in
                try call(partialOK: true) { out, err in fn(handle, buf.baseAddress, ptrs.count, dest, opts, cb, ctx, out, err) }
            }
        }
        return try decode(json)
    }

    static func take(_ p: UnsafeMutablePointer<CChar>?) -> String? {
        guard let p else { return nil }
        defer { fdp_free(p) }
        return String(cString: p)
    }

    /// Run a libfdp call that produces a string.  partialOK: FDP_E_PARTIAL
    /// still returns the (TransferResult) output.
    private func call(partialOK: Bool = false,
                      _ body: (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>,
                               UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>) -> Int32) throws -> String {
        var out: UnsafeMutablePointer<CChar>?
        var err: UnsafeMutablePointer<CChar>?
        let rc = body(&out, &err)
        let outString = FDPClient.take(out)
        let errString = FDPClient.take(err)
        if rc != 0 && !(partialOK && rc == FDPError.Code.partial.rawValue && outString != nil) {
            throw FDPError(code: rc, message: errString ?? String(cString: fdp_error_name(rc)))
        }
        return outString ?? ""
    }

    private func check(_ body: (UnsafeMutablePointer<UnsafeMutablePointer<CChar>?>) -> Int32) throws {
        var err: UnsafeMutablePointer<CChar>?
        let rc = body(&err)
        let e = FDPClient.take(err)
        if rc != 0 { throw FDPError(code: rc, message: e ?? String(cString: fdp_error_name(rc))) }
    }

    private func decode<T: Decodable>(_ s: String) throws -> T {
        do {
            return try JSONDecoder().decode(T.self, from: Data(s.utf8))
        } catch {
            throw FDPError(code: FDPError.Code.server.rawValue, message: "unexpected libfdp JSON: \(error)")
        }
    }
}

// MARK: - Formatting

enum Fmt {
    static func size(_ bytes: Int64) -> String {
        bytes < 0 ? "" : ByteCountFormatter.string(fromByteCount: bytes, countStyle: .binary)
    }

    static func duration(_ seconds: Int64) -> String {
        if seconds <= 0 { return "expired" }
        let h = seconds / 3600, m = (seconds % 3600) / 60
        return h > 0 ? "\(h)h\(String(format: "%02d", m))m" : "\(m)m\(String(format: "%02d", seconds % 60))s"
    }
}
