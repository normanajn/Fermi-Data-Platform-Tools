//
//  FDPBrowserApp.swift
//  FDP Browser
//
//  Native macOS client for the Fermi Data Platform: storage browser with
//  transfers, MetaCat metadata inspector, declaration and token management.
//

import SwiftUI

@main
struct FDPBrowserApp: App {
    @State private var model = AppModel()

    var body: some Scene {
        // Every window and tab gets its own BrowserState (directory, listing,
        // selection, history); the AppModel (client, tokens, transfers, log)
        // is shared.
        WindowGroup("FDP Browser") {
            BrowserWindow(app: model)
                .frame(minWidth: 1100, minHeight: 640)
        }
        .defaultSize(width: 1500, height: 900)
        .commands { BrowserCommands() }

        Window("MetaCat", id: "metacat") {
            MetaCatView().environment(model).frame(minWidth: 800, minHeight: 500)
        }

        Window("Diagnostics", id: "diagnostics") {
            DiagnosticsView().environment(model).frame(minWidth: 760, minHeight: 360)
        }

        Settings {
            SettingsView().environment(model)
        }
    }
}
