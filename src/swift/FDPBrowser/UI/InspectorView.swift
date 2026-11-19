//
//  InspectorView.swift
//  FDP Browser
//
//  Storage details and the MetaCat record of the selected entry.
//

import SwiftUI

struct InspectorView: View {
    @Environment(AppModel.self) private var model
    @Environment(BrowserState.self) private var browser

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                if let e = browser.singleSelection {
                    GroupBox("Storage") {
                        Grid(alignment: .leading, verticalSpacing: 4) {
                            row("Name", e.name)
                            row("Path", e.path)
                            if !e.isDirectory { row("Size", "\(Fmt.size(e.size)) (\(e.size) bytes)") }
                            row("Modified", e.modified?.formatted(.iso8601) ?? "")
                            ForEach(e.checksums.sorted(by: <), id: \.key) { k, v in row(k, v) }
                            row("URL", model.client?.url(for: e.path) ?? "")
                            row("Read role", (try? model.client?.roleFor(e.path, write: false)).flatMap { $0 }.map { $0.isEmpty ? "(public)" : $0 } ?? "")
                            row("Write role", (try? model.client?.roleFor(e.path, write: true)).flatMap { $0 } ?? "")
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                    }
                    GroupBox("MetaCat") {
                        if let data = browser.metacatRecord {
                            JSONOutline(data: data)
                        } else {
                            Text(e.isDirectory ? "Directories are not catalogued." : browser.metacatStatus)
                                .foregroundStyle(.secondary)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                    }
                } else if browser.selection.count > 1 {
                    Text("\(browser.selection.count) items selected").foregroundStyle(.secondary)
                } else {
                    Text("Select a file to see its storage details and MetaCat metadata.").foregroundStyle(.secondary)
                }
            }
            .padding()
        }
    }

    private func row(_ k: String, _ v: String) -> some View {
        GridRow(alignment: .firstTextBaseline) {
            Text(k).foregroundStyle(.secondary).fixedSize()
            Text(v)
                .textSelection(.enabled)
                .fixedSize(horizontal: false, vertical: true)   // wrap within the column
                .frame(maxWidth: .infinity, alignment: .leading)
        }
    }
}

/// Outline of an arbitrary JSON document.
struct JSONNode: Identifiable {
    let id = UUID()
    let key: String
    let value: String
    var children: [JSONNode]?

    static func build(_ key: String, _ v: Any) -> JSONNode {
        switch v {
        case let d as [String: Any]:
            return JSONNode(key: key, value: "{\(d.count)}", children: d.keys.sorted().map { build($0, d[$0]!) })
        case let a as [Any]:
            return JSONNode(key: key, value: "[\(a.count)]", children: a.enumerated().map { build("[\($0.offset)]", $0.element) })
        case is NSNull:
            return JSONNode(key: key, value: "null")
        case let n as NSNumber:
            if CFGetTypeID(n) == CFBooleanGetTypeID() { return JSONNode(key: key, value: n.boolValue ? "true" : "false") }
            let d = n.doubleValue
            return JSONNode(key: key, value: d == d.rounded() && abs(d) < 1e15 ? String(Int64(d)) : String(d))
        default:
            return JSONNode(key: key, value: "\(v)")
        }
    }
}

struct JSONOutline: View {
    let nodes: [JSONNode]

    init(data: Data) {
        let obj = (try? JSONSerialization.jsonObject(with: data, options: [.fragmentsAllowed])) ?? NSNull()
        // A single-record array is shown as the record itself.
        if let a = obj as? [Any], a.count == 1 {
            nodes = JSONNode.build("", a[0]).children ?? []
        } else {
            nodes = JSONNode.build("", obj).children ?? []
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            OutlineGroup(nodes, children: \.children) { n in
                HStack(alignment: .top) {
                    Text(n.key).foregroundStyle(.secondary).frame(width: 130, alignment: .leading)
                    Text(n.value)
                        .textSelection(.enabled)
                        .fixedSize(horizontal: false, vertical: true)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                .font(.callout)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}
