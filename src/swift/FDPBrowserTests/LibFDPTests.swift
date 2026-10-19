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
