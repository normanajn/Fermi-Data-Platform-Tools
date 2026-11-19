//
//  SettingsView.swift
//  FDP Browser
//
//  Edit the main libfdp configuration keys; saved as YAML to
//  ~/.config/fdp/fdp.yaml (environment and .env still take precedence).
//

import SwiftUI

struct SettingsView: View {
    @Environment(AppModel.self) private var model
    @State private var values: [String: String] = [:]
    @State private var status = ""

    static let keys = [
        "endpoints.webdav", "endpoints.xrootd", "endpoints.metacat", "endpoints.metacat_auth", "endpoints.amsc_data_api",
        "storage.default_protocol", "token.vault", "token.issuer", "token.htgettoken", "token.min_lifetime",
        "metacat.username", "transfer.parallel", "transfer.retries", "transfer.verify_checksum",
        // roles.<project>.issuer: htgettoken -i of the project's roles
        // (amsc:novaread and nova:novaread are different tokens).
        "roles.dune.issuer", "roles.dune.read", "roles.dune.write",
        "roles.mu2e.issuer", "roles.mu2e.read", "roles.mu2e.write",
        "roles.nova.issuer", "roles.nova.read", "roles.nova.write",
        "roles.amsc.issuer", "roles.amsc.read", "roles.amsc.write",
        "globus.client_id", "globus.domain",
    ]

    var body: some View {
        VStack(alignment: .leading) {
            Form {
                ForEach(Self.keys, id: \.self) { k in
                    TextField(k, text: Binding(get: { values[k] ?? "" }, set: { values[k] = $0 }))
                }
            }
            HStack {
                Text(status).font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button("Revert", action: load)
                Button("Save", action: save).keyboardShortcut(.defaultAction)
            }
        }
        .padding()
        .frame(width: 620)
        .onAppear(perform: load)
    }

    private func load() {
        guard let c = model.client else { return }
        for k in Self.keys { values[k] = (try? c.config(k)) ?? "" }
        status = ""
    }

    private func save() {
        guard let c = model.client else { return }
        do {
            for k in Self.keys { try c.setConfig(k, values[k] ?? "") }
            try c.saveConfig()
            status = "saved to ~/.config/fdp/fdp.yaml"
            model.refreshRoles()
            model.refreshAllBrowsers()
        } catch {
            status = error.localizedDescription
        }
    }
}
