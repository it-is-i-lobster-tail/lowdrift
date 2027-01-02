import SwiftUI

@main
struct LowdriftApp: App {
    @Environment(\.scenePhase) private var scenePhase

    var body: some Scene {
        WindowGroup {
            MainView(controller: AppEnvironment.shared.controller, library: AppEnvironment.shared.library, devices: AppEnvironment.shared.devices)
                .tint(Theme.accent)
                .onChange(of: scenePhase) { _, phase in
                    // Coming back to the app: make sure Play/Pause shows what the
                    // engine is really doing.
                    if phase == .active {
                        AppEnvironment.shared.controller.reconcile()
                        AppEnvironment.shared.devices.appBecameActive()
                    } else if phase == .background {
                        AppEnvironment.shared.devices.appWentToBackground()
                    }
                }
        }
    }
}
