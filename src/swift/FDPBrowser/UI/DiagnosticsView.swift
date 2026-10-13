//
//  DiagnosticsView.swift
//  FDP Browser
//

import SwiftUI

struct DiagnosticsView: View {
    @Environment(AppModel.self) private var model
    @State private var checks: [FDPCheck] = []
    @State private var running = false

    var body: some View {
        VStack {
            Table(checks) {
                TableColumn("Status") { c in
                    Text(c.status).foregroundStyle(c.status == "ok" ? .green : c.status == "FAIL" ? .red : c.status == "warn" ? .orange : .secondary)
                }
                .width(50)
                TableColumn("Check", value: \.name).width(min: 120, ideal: 140)
                TableColumn("Time") { c in Text(String(format: "%.2f s", c.seconds)).monospacedDigit() }.width(60)
                TableColumn("Detail") { c in Text(c.detail).textSelection(.enabled).help(c.detail) }
            }
            HStack {
                Text("Path: \(model.currentPath)").font(.caption)
                Spacer()
                if running { ProgressView().controlSize(.small) }
                Button("Run again", action: run).disabled(running)
            }
            .padding(8)
        }
        .onAppear(perform: run)
    }

    private func run() {
        guard let client = model.client else { return }
        running = true
        let path = model.currentPath
        Task.detached {
            let c = (try? client.diagnostics(path: path)) ?? []
            await MainActor.run { checks = c; running = false }
        }
    }
}
