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
        WindowGroup("FDP Browser") {
            ContentView()
                .environment(model)
                .frame(minWidth: 1100, minHeight: 640)
        }
        .defaultSize(width: 1500, height: 900)
        .commands {
            CommandGroup(after: .newItem) {
                Button("Refresh") { model.refresh() }.keyboardShortcut("r")
                Button("Enclosing Folder") { model.goUp() }.keyboardShortcut(.upArrow, modifiers: .command)
            }
        }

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
