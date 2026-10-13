//
//  MetaCatView.swift
//  FDP Browser
//
//  MetaCat namespaces / datasets / files and MQL queries.
//

import SwiftUI

struct MCItem: Identifiable, Hashable {
    enum Kind { case namespace, dataset, file }
    let id: String
    let kind: Kind
    let title: String
    let detail: String
    let record: Data
    var children: [MCItem]?
}

struct MetaCatView: View {
    @Environment(AppModel.self) private var model
    @State private var items: [MCItem] = []
    @State private var selection: MCItem.ID?
    @State private var query = ""
    @State private var withMeta = false
    @State private var status = ""
    @State private var queryResult: Data?

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                TextField("MQL, e.g. files from treasure:aoj limit 10", text: $query).onSubmit(runQuery)
                Toggle("metadata", isOn: $withMeta)
                Button("Run", action: runQuery)
                Button("Reload", action: reload)
                Divider().frame(height: 18)
                Text(model.metacatSession).font(.caption)
                Button("Log in") { model.metacatLogin() }
            }
            .padding(8)
            HSplitView {
                List(items, children: \.children, selection: $selection) { i in
                    HStack {
                        Image(systemName: i.kind == .namespace ? "folder" : i.kind == .dataset ? "tray.full" : "doc")
                        Text(i.title)
                        Spacer()
                        Text(i.detail).foregroundStyle(.secondary).font(.caption)
                    }
                }
                .frame(minWidth: 260)
                ScrollView {
                    if let d = selectedRecord { JSONOutline(data: d).padding() } else { Text(status).padding() }
                }
                .frame(minWidth: 360)
            }
        }
        .onAppear { if items.isEmpty { reload() }; model.refreshRoles() }
        .onChange(of: selection) { _, id in loadFiles(for: id) }
    }

    private var selectedRecord: Data? {
        if selection == "query" { return queryResult }
        return find(selection, in: items)?.record
    }

    private func find(_ id: String?, in list: [MCItem]) -> MCItem? {
        guard let id else { return nil }
        for i in list {
            if i.id == id { return i }
            if let c = i.children, let hit = find(id, in: c) { return hit }
        }
        return nil
    }

    private func reload() {
        guard let client = model.client else { return }
        status = "loading ..."
        Task.detached {
            do {
                let ns = try JSONSerialization.jsonObject(with: try client.metacat("namespaces")) as? [[String: Any]] ?? []
                let ds = try JSONSerialization.jsonObject(with: try client.metacat("datasets")) as? [[String: Any]] ?? []
                var out: [MCItem] = []
                for n in ns {
                    let name = n["name"] as? String ?? "?"
                    let kids = ds.filter { $0["namespace"] as? String == name }.map { d -> MCItem in
                        let dn = d["name"] as? String ?? "?"
                        return MCItem(id: "ds:\(name):\(dn)", kind: .dataset, title: dn,
                                      detail: "\((d["file_count"] as? NSNumber)?.intValue ?? 0) files",
                                      record: (try? JSONSerialization.data(withJSONObject: d)) ?? Data(), children: [])
                    }
                    out.append(MCItem(id: "ns:\(name)", kind: .namespace, title: name, detail: "\(kids.count) datasets",
                                      record: (try? JSONSerialization.data(withJSONObject: n)) ?? Data(),
                                      children: kids.isEmpty ? nil : kids))
                }
                let result = out
                await MainActor.run { items = result; status = "" }
            } catch {
                await MainActor.run { status = error.localizedDescription }
            }
        }
    }

    private func loadFiles(for id: String?) {
        guard let client = model.client, let id, id.hasPrefix("ds:"),
              let item = find(id, in: items), item.children?.isEmpty ?? false else { return }
        let did = String(id.dropFirst(3))
        Task.detached {
            let data = (try? client.metacat("dataset_files", ["did": did, "with_metadata": true])) ?? Data("[]".utf8)
            let files = (try? JSONSerialization.jsonObject(with: data) as? [[String: Any]]) ?? []
            let kids = files.map { f in
                MCItem(id: "f:\(f["namespace"] ?? ""):\(f["name"] ?? "")", kind: .file, title: f["name"] as? String ?? "?",
                       detail: Fmt.size((f["size"] as? NSNumber)?.int64Value ?? 0),
                       record: (try? JSONSerialization.data(withJSONObject: f)) ?? Data(), children: nil)
            }
            await MainActor.run { items = replace(id, with: kids, in: items) }
        }
    }

    private func replace(_ id: String, with kids: [MCItem], in list: [MCItem]) -> [MCItem] {
        list.map { i in
            var c = i
            if i.id == id { c.children = kids } else if let ch = i.children { c.children = replace(id, with: kids, in: ch) }
            return c
        }
    }

    private func runQuery() {
        guard let client = model.client, !query.isEmpty else { return }
        let q = query, meta = withMeta
        status = "running query ..."
        Task.detached {
            do {
                let data = try client.metacat("query", ["mql": q, "with_metadata": meta])
                let n = (try JSONSerialization.jsonObject(with: data) as? [Any])?.count ?? 0
                await MainActor.run {
                    queryResult = data
                    items.removeAll { $0.id == "query" }
                    items.insert(MCItem(id: "query", kind: .dataset, title: "Query: \(q)", detail: "\(n) files", record: data,
                                        children: nil), at: 0)
                    selection = "query"
                }
            } catch {
                await MainActor.run { status = error.localizedDescription; selection = nil }
            }
        }
    }
}
