//
//  LibFDPTests.swift
//  FDP Browser tests - the Swift wrapper over the libfdp C ABI (no network).
//

import XCTest
@testable import FDP_Browser

final class LibFDPTests: XCTestCase {
    private func client() throws -> FDPClient { try FDPClient(configPath: "", envFile: "/dev/null") }

    func testVersion() {
        XCTAssertFalse(FDPClient.version.isEmpty)
    }

    /// The About panel shows CFBundleShortVersionString; the build phase sets
    /// it from VERSION, so it must equal libfdp's version (was stuck at 0.15.0).
    func testAppVersionMatchesLibfdp() {
        let app = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String
        XCTAssertEqual(app, FDPClient.version)
    }

    func testConfigRoundTrip() throws {
        let c = try client()
        try c.setConfig("transfer.parallel", "7")
        XCTAssertEqual(try c.config("transfer.parallel"), "7")
        XCTAssertThrowsError(try c.setConfig("no.such.key", "1")) { e in
            XCTAssertEqual((e as? FDPError)?.code, .config)
        }
        XCTAssertTrue(try c.configYAML().contains("parallel: 7"))
    }

    func testRoles() throws {
        let c = try client()
        XCTAssertEqual(try c.roleFor("/amsc/dune/x", write: true), "dunewrite")
        XCTAssertEqual(try c.roleFor("/amsc/public/x", write: false), "")
        let roles = try c.roles()
        XCTAssertTrue(roles.contains { $0.project == "amsc" && $0.read == "amscana" })
        XCTAssertTrue(roles.contains { $0.project == "nova" && $0.issuer == "amsc" && $0.read_ref == "amsc:novaread" })
        try c.setConfig("roles.nova.issuer", "nova")
        XCTAssertEqual(try c.tokenFor("/amsc/nova/x", write: false).ref, "nova:novaread")
    }

    func testTokenFor() throws {
        let c = try client()
        let pub = try c.tokenFor("/amsc/public/x", write: false)
        XCTAssertEqual(pub.reason, "anonymous")
        XCTAssertNil(pub.token)
        XCTAssertEqual(pub.summary, "no token (public read)")
        XCTAssertEqual(try c.tokenFor("/amsc/dune/x", write: true).role, "dunewrite")
    }

    func testNetworkErrorMapsToCode() throws {
        let c = try client()
        try c.setConfig("endpoints.webdav", "http://127.0.0.1:9")
        try c.setConfig("transfer.retries", "0")
        XCTAssertThrowsError(try c.list("/amsc/public")) { e in
            XCTAssertEqual((e as? FDPError)?.code, .network)
        }
    }

    func testMetaCatValidate() throws {
        let c = try client()
        let files = #"[{"name":"a b","size":1,"metadata":{}}]"#
        let data = try c.metacat("validate", ["namespace": "ns", "files": files])
        let probs = try JSONSerialization.jsonObject(with: data) as? [[String: Any]]
        XCTAssertTrue(probs?.contains { ($0["message"] as? String ?? "").contains("characters outside") } ?? false)
    }

    /// Clear token (sidebar context menu): removes libfdp's own cache file
    /// for the role, and nothing else.
    func testDestroyToken() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("fdp-destroy-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let c = try client()
        try c.setConfig("token.dir", dir.path)
        func b64(_ o: [String: Any]) throws -> String {
            try JSONSerialization.data(withJSONObject: o).base64EncodedString()
                .replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_")
                .replacingOccurrences(of: "=", with: "")
        }
        let now = Int(Date().timeIntervalSince1970)
        let jwt = try b64(["alg": "RS256"]) + "." +
            b64(["sub": "t", "iss": "https://cilogon.org/fermilab", "wlcg.groups": ["/amsc/duneread"],
                 "iat": now, "exp": now + 3600]) + ".c2ln"
        let own = dir.appendingPathComponent("fdp_bt_u\(getuid())_amsc_duneread")
        try (jwt + "\n").write(to: own, atomically: true, encoding: .utf8)
        XCTAssertEqual(try c.tokenStatus("duneread")?.source, own.path)
        try c.destroyToken("duneread")
        XCTAssertFalse(FileManager.default.fileExists(atPath: own.path))
        XCTAssertNil(try c.tokenStatus("duneread"))
        XCTAssertNoThrow(try c.destroyToken("duneread"))   // nothing left: not an error
        // The sidebar passes ISSUER:ROLE (per-project issuers)
        try (jwt + "\n").write(to: own, atomically: true, encoding: .utf8)
        try c.destroyToken("amsc:duneread")
        XCTAssertFalse(FileManager.default.fileExists(atPath: own.path))
    }

    func testEntryDecoding() throws {
        let json = #"{"path":"/amsc/x/f.h5","name":"f.h5","type":"file","size":12,"mtime":1700000000,"mtime_utc":"","checksums":{"adler32":"0a0b0c0d"}}"#
        let e = try JSONDecoder().decode(FDPEntry.self, from: Data(json.utf8))
        XCTAssertFalse(e.isDirectory)
        XCTAssertEqual(e.checksums["adler32"], "0a0b0c0d")
        XCTAssertNotNil(e.modified)
    }

    func testJSONOutline() {
        let n = JSONNode.build("", ["a": 1, "b": ["x", true], "c": NSNull()] as [String: Any])
        XCTAssertEqual(n.children?.count, 3)
        XCTAssertEqual(n.children?.first { $0.key == "b" }?.children?.last?.value, "true")
    }
}

/// Issue #8: only the latest navigation may change the listing, its loading
/// state or its error, whatever order the results arrive in.
@MainActor
final class NavigationTests: XCTestCase {
    private func entry(_ path: String) -> FDPEntry {
        FDPEntry(path: path, name: (path as NSString).lastPathComponent, type: "file", size: 1, mtime: 0, checksums: [:])
    }

    func testFailureOfSupersededNavigationIsIgnored() {
        let m = BrowserState(app: AppModel())
        let a = m.beginNavigation("/amsc/A")
        let b = m.beginNavigation("/amsc/B")
        let f = entry("/amsc/B/f")
        m.finishNavigation(b, path: "/amsc/B", entries: [f], error: nil)
        m.finishNavigation(a, path: "/amsc/A", entries: [], error: "A failed")   // A fails after B succeeded
        XCTAssertEqual(m.currentPath, "/amsc/B")
        XCTAssertEqual(m.entries, [f])
        XCTAssertNil(m.listError)
        XCTAssertFalse(m.listing)
        XCTAssertTrue(m.app.log.last?.contains("A failed") ?? false)   // still logged
    }

    func testOlderRefreshOfSamePathIsIgnored() {
        let m = BrowserState(app: AppModel())
        let r1 = m.beginNavigation("/amsc/B", recordHistory: false)
        let r2 = m.beginNavigation("/amsc/B", recordHistory: false)
        let f = entry("/amsc/B/f")
        m.finishNavigation(r2, path: "/amsc/B", entries: [f], error: nil)
        m.finishNavigation(r1, path: "/amsc/B", entries: [], error: "late")
        XCTAssertEqual(m.entries, [f])
        XCTAssertNil(m.listError)
        // an older success does not replace a newer listing either
        let r3 = m.beginNavigation("/amsc/B", recordHistory: false)
        m.finishNavigation(r3, path: "/amsc/B", entries: [], error: nil)
        m.finishNavigation(r2, path: "/amsc/B", entries: [f], error: nil)
        XCTAssertEqual(m.entries, [])
    }

    /// Delete from the file context menu: confirmation first, nothing removed
    /// until deletePending(); cancelling clears the request.
    func testDeleteNeedsConfirmation() {
        let m = BrowserState(app: AppModel())
        XCTAssertTrue(m.pendingDelete.isEmpty)
        m.requestDelete(["/amsc/dune/x/a.dat", "/amsc/dune/x/sub"])
        XCTAssertEqual(m.pendingDelete, ["/amsc/dune/x/a.dat", "/amsc/dune/x/sub"])
        m.pendingDelete = []   // Cancel in the dialog
        XCTAssertTrue(m.pendingDelete.isEmpty)
    }

    /// Each window/tab has its own BrowserState: navigating, selecting or
    /// asking to delete in one leaves the other alone; both share AppModel.
    func testWindowsAreIndependent() {
        let app = AppModel()
        let w1 = BrowserState(app: app, path: "/amsc/public")
        let w2 = BrowserState(app: app, path: w1.currentPath)   // new tab opened from w1
        app.register(w1)
        app.register(w2)
        let n1 = w1.beginNavigation("/amsc/dune")
        w1.finishNavigation(n1, path: "/amsc/dune", entries: [entry("/amsc/dune/a")], error: nil)
        w1.selection = ["/amsc/dune/a"]
        w1.requestDelete(["/amsc/dune/a"])
        XCTAssertEqual(w1.currentPath, "/amsc/dune")
        XCTAssertEqual(w2.currentPath, "/amsc/public")
        XCTAssertTrue(w2.entries.isEmpty && w2.selection.isEmpty && w2.pendingDelete.isEmpty)
        XCTAssertEqual(w1.history, ["/amsc/public"])
        XCTAssertTrue(w2.history.isEmpty)
        // the active window's directory follows its navigation; another window's does not
        app.activate(w2)
        _ = w1.beginNavigation("/amsc/mu2e")
        XCTAssertEqual(app.activePath, "/amsc/public")
        app.activate(w1)
        XCTAssertEqual(app.activePath, "/amsc/mu2e")
        XCTAssertTrue(w1.app === w2.app)
    }

    func testCurrentFailureIsShown() {
        let m = BrowserState(app: AppModel())
        let c = m.beginNavigation("/amsc/C")
        m.finishNavigation(c, path: "/amsc/C", entries: [], error: "denied")
        XCTAssertEqual(m.listError, "denied")
        XCTAssertTrue(m.entries.isEmpty)
        XCTAssertFalse(m.listing)
    }
}
