//
//  DeclareView.swift
//  FDP Browser
//
//  Generate AmSC/MetaCat metadata for selected FDP files or directories,
//  validate it and declare it (creating the namespace and dataset if needed).
//

import SwiftUI

struct DeclareView: View {
    @Environment(AppModel.self) private var model
    @Environment(\.dismiss) private var dismiss
    let paths: [String]

    @State private var namespace = ""
    @State private var dataset = ""
    @State private var description = ""
    @State private var datasetDescription = ""
    @State private var fileExtension = ""
    @State private var nsubdirs = 0
    @State private var badNames = "abort"
    @State private var sha256 = true
    @State private var ownerRole = ""
    @State private var dryRun = false
    @State private var files: [[String: Any]] = []
    @State private var problems: [(String, Bool)] = []
    @State private var status = ""
    @State private var busy = false

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Declare to MetaCat").font(.title2)
            Text(paths.joined(separator: ", ")).font(.caption).foregroundStyle(.secondary).lineLimit(2)
            Form {
                TextField("Namespace", text: $namespace)
                TextField("Dataset", text: $dataset)
                TextField("File description", text: $description, prompt: Text("This is a file from the <dataset> dataset"))
                TextField("Dataset description", text: $datasetDescription)
                TextField("Extension", text: $fileExtension, prompt: Text(".h5 (empty: all files)"))
                Stepper("Directories in names: \(nsubdirs)", value: $nsubdirs, in: 0...20)
                Picker("Invalid names", selection: $badNames) {
                    Text("abort").tag("abort"); Text("ignore").tag("ignore"); Text("fix").tag("fix")
                }
                Toggle("Compute sha256 (reads every file)", isOn: $sha256)
                TextField("Owner role (new namespace)", text: $ownerRole, prompt: Text("\(namespace)_write"))
                Toggle("Dry run (MetaCat validates, nothing stored)", isOn: $dryRun)
            }
            List {
                ForEach(Array(problems.enumerated()), id: \.offset) { _, p in
                    Text(p.0).foregroundStyle(p.1 ? .red : .orange)
                }
                ForEach(Array(files.enumerated()), id: \.offset) { _, f in
                    HStack {
                        Text(f["name"] as? String ?? "?")
                        Spacer()
                        Text(Fmt.size((f["size"] as? NSNumber)?.int64Value ?? 0)).monospacedDigit()
                    }
                }
            }
            .frame(minHeight: 160)
            HStack {
                Text(status).font(.caption).foregroundStyle(.secondary)
                Spacer()
                if busy { ProgressView().controlSize(.small) }
                Button("Close") { dismiss() }
                Button("Generate") { generate() }.disabled(busy || namespace.isEmpty || dataset.isEmpty)
                Button("Declare") { declare() }
                    .disabled(busy || files.isEmpty || problems.contains { $0.1 })
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding()
        .frame(minWidth: 640, minHeight: 640)
        .onAppear {
            let first = paths.first ?? ""
            let parts = first.split(separator: "/").map(String.init)
            if parts.count >= 2 { namespace = parts[1] == "public" && parts.count >= 3 ? parts[2] : parts[1] }
            dataset = (first as NSString).lastPathComponent
        }
    }

    private func generate() {
        guard let client = model.client else { return }
        busy = true
        status = "generating ..."
        let args: [String: Any] = ["namespace": namespace, "dataset": dataset, "description": description,
                                   "extension": fileExtension, "nsubdirs": nsubdirs, "bad_names": badNames,
                                   "sha256": sha256, "remote": true]
        let paths = paths
        Task.detached {
            do {
                var all: [[String: Any]] = []
                var notes: [String] = []
                for p in paths {
                    let e = try client.stat(p)
                    var a = args
                    a["directory"] = e.isDirectory ? e.path : (e.path as NSString).deletingLastPathComponent
                    if !e.isDirectory { a["recursive"] = false }
                    let data = try client.metacat("generate", a)
                    let obj = try JSONSerialization.jsonObject(with: data) as? [String: Any] ?? [:]
                    if let bad = obj["bad"] as? [String], !bad.isEmpty {
                        throw FDPError(code: 2, message: "invalid file names (choose ignore or fix):\n" + bad.joined(separator: "\n"))
                    }
                    notes += (obj["skipped"] as? [String] ?? []).map { "skipped: \($0)" }
                    notes += (obj["renamed"] as? [String] ?? []).map { "renamed: \($0)" }
                    for f in obj["files"] as? [[String: Any]] ?? [] {
                        let fp = (f["metadata"] as? [String: Any])?["fn.path"] as? String
                        if e.isDirectory || fp == e.path { all.append(f) }
                    }
                }
                let filesJSON = try JSONSerialization.data(withJSONObject: all)
                let v = try client.metacat("validate", ["namespace": args["namespace"]!,
                                                         "files": String(data: filesJSON, encoding: .utf8)!])
                let probs = (try JSONSerialization.jsonObject(with: v) as? [[String: Any]] ?? []).map {
                    ("\(($0["fatal"] as? Bool ?? true) ? "error" : "warning"): \($0["item"] ?? ""): \($0["message"] ?? "")",
                     $0["fatal"] as? Bool ?? true)
                }
                let sendable = filesJSON
                let finalNotes = notes
                await MainActor.run {
                    files = (try? JSONSerialization.jsonObject(with: sendable) as? [[String: Any]]) ?? []
                    problems = probs + finalNotes.map { ($0, false) }
                    status = "\(files.count) file record(s)"
                    busy = false
                }
            } catch {
                await MainActor.run {
                    status = error.localizedDescription
                    busy = false
                }
            }
        }
    }

    private func declare() {
        guard let client = model.client else { return }
        busy = true
        status = "declaring ..."
        let ns = namespace, ds = dataset, dsd = datasetDescription, owner = ownerRole, dry = dryRun
        let filesJSON = String(data: (try? JSONSerialization.data(withJSONObject: files)) ?? Data("[]".utf8), encoding: .utf8)!
        let firstDir = (((files.first?["metadata"] as? [String: Any])?["fn.path"] as? String ?? "/") as NSString).deletingLastPathComponent
        Task.detached {
            do {
                let did = "\(ns):\(ds)"
                do { _ = try client.metacat("dataset", ["did": did]) } catch let e as FDPError where e.code == .notFound {
                    if dry { throw FDPError(code: 5, message: "dry run: dataset \(did) does not exist yet and would be created") }
                    do { _ = try client.metacat("get_namespace", ["name": ns]) } catch {}
                    _ = try? client.metacat("create_namespace", ["name": ns, "owner_role": owner])
                    let meta = try client.metacat("dataset_metadata", ["dataset": ds, "description": dsd, "remote_dir": firstDir])
                    _ = try client.metacat("create_dataset", ["did": did, "metadata": String(data: meta, encoding: .utf8)!,
                                                              "description": dsd])
                }
                let out = try client.metacat("declare_files", ["dataset": did, "files": filesJSON, "dry_run": dry])
                let n = (try JSONSerialization.jsonObject(with: out) as? [Any])?.count ?? 0
                await MainActor.run {
                    status = dry ? "dry run ok: \(n) file(s) would be declared into \(did)" : "declared \(n) file(s) into \(did)"
                    model.append(status)
                    busy = false
                }
            } catch {
                await MainActor.run {
                    status = error.localizedDescription
                    model.append("declare failed: \(error.localizedDescription)")
                    busy = false
                }
            }
        }
    }
}
