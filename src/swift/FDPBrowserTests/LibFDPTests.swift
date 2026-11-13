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
        let m = AppModel()
        let a = m.beginNavigation("/amsc/A")
        let b = m.beginNavigation("/amsc/B")
        let f = entry("/amsc/B/f")
        m.finishNavigation(b, path: "/amsc/B", entries: [f], error: nil)
        m.finishNavigation(a, path: "/amsc/A", entries: [], error: "A failed")   // A fails after B succeeded
        XCTAssertEqual(m.currentPath, "/amsc/B")
        XCTAssertEqual(m.entries, [f])
        XCTAssertNil(m.listError)
        XCTAssertFalse(m.listing)
        XCTAssertTrue(m.log.last?.contains("A failed") ?? false)   // still logged
    }

    func testOlderRefreshOfSamePathIsIgnored() {
        let m = AppModel()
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

    func testCurrentFailureIsShown() {
        let m = AppModel()
        let c = m.beginNavigation("/amsc/C")
        m.finishNavigation(c, path: "/amsc/C", entries: [], error: "denied")
        XCTAssertEqual(m.listError, "denied")
        XCTAssertTrue(m.entries.isEmpty)
        XCTAssertFalse(m.listing)
    }
}
