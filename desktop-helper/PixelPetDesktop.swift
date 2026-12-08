import AppKit
import ApplicationServices
import CoreGraphics
import Foundation

private struct Shortcut {
    let bundleIDs: [String]
    let standardPaths: [String]
    var sourceNames: [String] = []

    var installedURL: URL? {
        for id in bundleIDs {
            if let url = NSWorkspace.shared.urlForApplication(withBundleIdentifier: id),
               Bundle(url: url)?.bundleIdentifier == id {
                return url
            }
        }
        return standardPaths.lazy.map { URL(fileURLWithPath: $0, isDirectory: true) }.first {
            guard let id = Bundle(url: $0)?.bundleIdentifier else { return false }
            return bundleIDs.contains(id)
        }
    }
}

private let shortcuts = [
    Shortcut(bundleIDs: ["com.tencent.xinWeChat"], standardPaths: ["/Applications/WeChat.app"],
             sourceNames: ["微信", "WeChat", "Weixin"]),
    Shortcut(bundleIDs: ["com.alibaba.DingTalkMac", "com.laiwang.DingTalk"],
             standardPaths: ["/Applications/DingTalk.app"],
             sourceNames: ["钉钉", "釘釘", "DingTalk"]),
    Shortcut(bundleIDs: ["com.bytedance.macos.feishu", "com.electron.lark",
                         "com.larksuite.macos.lark"],
             standardPaths: ["/Applications/Feishu.app", "/Applications/Lark.app"],
             sourceNames: ["飞书", "飛書", "Feishu", "Lark"]),
    Shortcut(bundleIDs: ["com.microsoft.teams2", "com.microsoft.teams"],
             standardPaths: ["/Applications/Microsoft Teams.app"],
             sourceNames: ["Microsoft Teams", "Teams", "Microsoft Teams (work or school)"]),
    Shortcut(bundleIDs: ["com.microsoft.Outlook"],
             standardPaths: ["/Applications/Microsoft Outlook.app"],
             sourceNames: ["Microsoft Outlook", "Outlook"]),
]

private func emit(_ fields: [String: Any]) {
    guard let bytes = try? JSONSerialization.data(withJSONObject: fields),
          let line = String(data: bytes, encoding: .utf8) else { return }
    print(line)
    fflush(stdout)
}

private func axValue(_ element: AXUIElement, _ attribute: String) -> CFTypeRef? {
    var value: CFTypeRef?
    guard AXUIElementCopyAttributeValue(element, attribute as CFString, &value) == .success else {
        return nil
    }
    return value
}

private func axText(_ element: AXUIElement, _ attribute: String) -> String {
    (axValue(element, attribute) as? String ?? "").trimmingCharacters(in: .whitespacesAndNewlines)
}

private func axChildren(_ element: AXUIElement) -> [AXUIElement] {
    axValue(element, kAXChildrenAttribute) as? [AXUIElement] ?? []
}

private func walkAX(_ roots: [AXUIElement], limit: Int,
                    visit: (AXUIElement) -> Bool) {
    var pending = Array(roots.prefix(limit).reversed())
    var visited: Set<AXUIElement> = []
    while let element = pending.popLast(), visited.count < limit {
        guard visited.insert(element).inserted else { continue }
        if visit(element) {
            pending.append(contentsOf: axChildren(element).prefix(limit - visited.count).reversed())
        }
    }
}

private func normalized(_ text: String) -> String {
    text.split(whereSeparator: \.isWhitespace).joined(separator: " ")
}

private func bounded(_ text: String, bytes: Int) -> String {
    var result = ""
    var remaining = bytes
    for character in normalized(text) {
        let size = String(character).utf8.count
        guard size <= remaining else { break }
        result.append(character)
        remaining -= size
    }
    return result
}

private struct Banner {
    let id: String
    let source: Int
    let title: String
    let subtitle: String
    let body: String

    var hasDetails: Bool { !title.isEmpty || !subtitle.isEmpty || !body.isEmpty }
}

private struct NotificationSource {
    let slot: Int
    let names: Set<String>
}

private func readBanner(id: String, sourceLabels: Set<String>, text: [String: String],
                        sources: [NotificationSource], details: Bool,
                        description: () -> String) -> Banner? {
    let structuralMatches = sources.filter { !$0.names.isDisjoint(with: sourceLabels) }
    let source: NotificationSource?
    if structuralMatches.count == 1 {
        source = structuralMatches.first
    } else if structuralMatches.isEmpty, let title = text["title"], !title.isEmpty {
        let label = normalized(description()).lowercased()
        let separators = [", ", "，", ": ", "：", " · "]
        let normalizedTitle = title.lowercased()
        let matches = sources.filter { app in
            app.names.contains { name in
                // The label must add an app name in front of the separately exposed title.
                separators.contains { separator in
                    let prefix = name + separator + normalizedTitle
                    return label == prefix || separators.contains { label.hasPrefix(prefix + $0) }
                }
            }
        }
        source = matches.count == 1 ? matches.first : nil
    } else {
        source = nil
    }
    guard let source else { return nil }

    func preview(_ field: String, maxBytes: Int) -> String {
        guard details, let value = text[field], !value.isEmpty else { return "" }
        let key = value.lowercased()
        let generic: Set<String> = ["notification", "notifications", "new notification",
                                    "new message", "通知", "新通知", "新消息", "有新消息"]
        guard !source.names.contains(key), !generic.contains(key) else { return "" }
        return bounded(value, bytes: maxBytes)
    }

    // The AX banner UUID is normally present. Title is a fallback for older banners.
    let identity = id.isEmpty ? String(text["title", default: ""].hashValue) : id
    return Banner(id: "\(source.slot):\(identity)", source: source.slot,
                  title: preview("title", maxBytes: 81),
                  subtitle: preview("subtitle", maxBytes: 81),
                  body: preview("body", maxBytes: 420))
}

private final class BannerReader {
    private let roles: Set<String> = ["AXNotificationCenterBanner", "AXNotificationCenterAlert"]
    private let sourceFields: Set<String> = ["app", "appname", "application", "applicationname",
                                             "appidentifier", "bundleidentifier"]
    private var app: AXUIElement?
    private var pid: pid_t = 0
    private var installedSources: [NotificationSource] = []

    func reloadSources() {
        installedSources = shortcuts.enumerated().compactMap { slot, app in
            guard !app.sourceNames.isEmpty, let url = app.installedURL else { return nil }
            var names = Set((app.sourceNames + app.bundleIDs).map { $0.lowercased() })
            let bundle = Bundle(url: url)
            for key in ["CFBundleDisplayName", "CFBundleName"] {
                if let name = bundle?.object(forInfoDictionaryKey: key) as? String {
                    names.insert(normalized(name).lowercased())
                }
            }
            return NotificationSource(slot: slot, names: names)
        }
    }

    // Return nil if Notification Center is restarting or the AX call timed out.
    func dockBadges() -> [Int]? {
        guard let dock = NSRunningApplication.runningApplications(
            withBundleIdentifier: "com.apple.dock"
        ).first else { return nil }
        let root = AXUIElementCreateApplication(dock.processIdentifier)
        AXUIElementSetMessagingTimeout(root, 0.2)
        let lists = axChildren(root)
        guard !lists.isEmpty else { return nil }
        var badges = Array(repeating: 0, count: 5)
        walkAX(lists, limit: 160) { item in
            let subrole = axText(item, kAXSubroleAttribute)
            let role = axText(item, kAXRoleAttribute)
            guard subrole == "AXApplicationDockItem" || role == "AXApplicationDockItem" else {
                return role == "AXList" || role == "AXGroup"
            }
            let title = normalized(axText(item, kAXTitleAttribute)).lowercased()
            let url = axValue(item, kAXURLAttribute) as? URL
            let bundleID = url.flatMap { Bundle(url: $0)?.bundleIdentifier }?.lowercased()
            guard let source = installedSources.first(where: { source in
                if let bundleID { return source.names.contains(bundleID) }
                return source.names.contains(title)
            }) else { return false }
            let value = axText(item, "AXStatusLabel")
            guard !value.isEmpty else { return false }
            if let count = Int(value) {
                if count > 0 {
                    let previous = badges[source.slot] == 255 ? 0 : badges[source.slot]
                    badges[source.slot] = max(previous, min(100, count))
                }
            } else if let count = Int(value.dropLast()), value.hasSuffix("+"), count > 0 {
                badges[source.slot] = 100
            } else if badges[source.slot] == 0 {
                badges[source.slot] = 255
            }
            return false
        }
        return badges
    }

    private func isBanner(_ element: AXUIElement) -> Bool {
        roles.contains(axText(element, kAXSubroleAttribute)) ||
            roles.contains(axText(element, kAXRoleAttribute))
    }

    func scan(details: Bool) -> [Banner]? {
        guard let process = NSRunningApplication.runningApplications(
            withBundleIdentifier: "com.apple.notificationcenterui"
        ).first else { return nil }
        if pid != process.processIdentifier || app == nil {
            pid = process.processIdentifier
            app = AXUIElementCreateApplication(pid)
            if let app { AXUIElementSetMessagingTimeout(app, 0.2) }
        }
        guard let app else { return nil }
        var windows: CFTypeRef?
        let result = AXUIElementCopyAttributeValue(app, kAXWindowsAttribute as CFString, &windows)
        if result == .noValue { return [] }
        guard result == .success, let roots = windows as? [AXUIElement] else { return nil }
        var banners: [Banner] = []
        walkAX(roots, limit: 64) { element in
            if let isHidden = axValue(element, kAXHiddenAttribute) as? Bool, isHidden { return false }
            guard isBanner(element) else { return true }
            if let banner = read(element, details: details) { banners.append(banner) }
            return false
        }
        return banners
    }

    private func read(_ element: AXUIElement, details: Bool) -> Banner? {
        let id = axText(element, kAXIdentifierAttribute)
        var sourceLabels: Set<String> = [normalized(id).lowercased()]
        var text: [String: String] = [:]
        walkAX(axChildren(element), limit: 24) { child in
            if let isHidden = axValue(child, kAXHiddenAttribute) as? Bool, isHidden { return false }
            let role = axText(child, kAXRoleAttribute)
            let identifier = axText(child, kAXIdentifierAttribute).lowercased()
            let field = identifier.replacingOccurrences(of: "notification", with: "")
                                  .filter { $0.isLetter }
            if role == kAXImageRole || sourceFields.contains(field) {
                for key in [kAXDescriptionAttribute, kAXTitleAttribute, kAXValueAttribute] {
                    sourceLabels.insert(normalized(axText(child, key)).lowercased())
                }
            } else if role == kAXStaticTextRole,
                      field == "title" || (details && (field == "subtitle" || field == "body")) {
                let value = axText(child, kAXValueAttribute)
                let fieldText = value.isEmpty ? axText(child, kAXTitleAttribute) : value
                text[field] = normalized(fieldText)
            }
            // Never walk reply controls, widgets, or another notification nested in a group.
            return role == kAXGroupRole && !isBanner(child)
        }

        return readBanner(id: id, sourceLabels: sourceLabels, text: text,
                          sources: installedSources, details: details) {
            axText(element, kAXDescriptionAttribute)
        }
    }
}

private final class Station {
    private let preferences = UserDefaults.standard
    private let reader = BannerReader()
    private var capture: Bool
    private var preview: Bool
    private var trustState = -1
    private var activeBanners: Set<String> = []
    private var initialScan = true
    private var sessionPaused = false
    private var oldestDetail: TimeInterval?
    private var badges = Array(repeating: 0, count: 5)
    private var observers: [NSObjectProtocol] = []

    init() {
        capture = preferences.bool(forKey: "MirrorNotifications")
        preview = preferences.bool(forKey: "ShowNotificationPreview")
    }

    func start() {
        reader.reloadSources()
        let center = NSWorkspace.shared.notificationCenter
        for name in [NSWorkspace.sessionDidResignActiveNotification,
                     NSWorkspace.screensDidSleepNotification] {
            observers.append(center.addObserver(forName: name, object: nil, queue: .main) {
                [weak self] _ in self?.pause()
            })
        }
        for name in [NSWorkspace.sessionDidBecomeActiveNotification,
                     NSWorkspace.screensDidWakeNotification] {
            observers.append(center.addObserver(forName: name, object: nil, queue: .main) {
                [weak self] _ in self?.resume()
            })
        }
        let distributed = DistributedNotificationCenter.default()
        for (name, locked) in [("com.apple.screenIsLocked", true), ("com.apple.screenIsUnlocked", false)] {
            observers.append(distributed.addObserver(
                forName: Notification.Name(name), object: nil, queue: .main
            ) { [weak self] _ in
                if locked { self?.pause() } else { self?.resume() }
            })
        }
        reportSettings()
        Timer.scheduledTimer(withTimeInterval: 0.8, repeats: true) { [weak self] _ in
            self?.scan()
        }
    }

    private func pause() {
        sessionPaused = true
        initialScan = true
        clear()
        updateBadges()
    }

    private func resume() {
        sessionPaused = false
        initialScan = true
    }

    private func sessionIsVisible() -> Bool {
        guard !sessionPaused, CGDisplayIsAsleep(CGMainDisplayID()) == 0,
              let session = CGSessionCopyCurrentDictionary() as? [String: Any],
              session[kCGSessionOnConsoleKey as String] as? Bool == true,
              session[kCGSessionLoginDoneKey as String] as? Bool == true else { return false }
        // CoreGraphics provides the lock flag only for a locked console session.
        return (session["CGSSessionScreenIsLocked"] as? Bool) != true
    }

    private func reportSettings(force: Bool = false) {
        let state = !capture ? 0 : AXIsProcessTrusted() ? 2 : 1
        guard force || state != trustState else { return }
        if trustState == 2 && state != 2 { clear(); updateBadges() }
        trustState = state
        emit(["kind": "settings", "state": state, "preview": preview])
    }

    private func clear(all: Bool = false) {
        oldestDetail = nil
        emit(["kind": "clear", "all": all])
    }

    private func updateBadges(_ current: [Int] = Array(repeating: 0, count: 5)) {
        guard current != badges else { return }
        badges = current
        emit(["kind": "badges", "values": badges])
    }

    private func scan() {
        reportSettings()
        guard trustState == 2 else { return }
        let now = Date().timeIntervalSince1970
        guard sessionIsVisible() else {
            initialScan = true
            if oldestDetail != nil { clear() }
            updateBadges()
            return
        }
        if let current = reader.dockBadges() { updateBadges(current) }
        if let oldestDetail, now - oldestDetail >= 300 { clear() }
        guard let banners = reader.scan(details: preview) else { return }
        let current = Set(banners.map(\.id))
        defer {
            activeBanners = current
            initialScan = false
        }
        guard !initialScan else { return }
        // If System Settings suppresses content in a banner, discard cached previews.
        if preview, oldestDetail != nil, banners.contains(where: { !$0.hasDetails }) {
            clear()
        }
        for banner in banners where !activeBanners.contains(banner.id) {
            emit(["kind": "notice", "id": banner.id, "source": banner.source, "time": Int(now),
                  "title": banner.title, "subtitle": banner.subtitle, "body": banner.body])
            if banner.hasDetails && oldestDetail == nil { oldestDetail = now }
        }
    }

    func execute(_ line: String) {
        guard let command = try? JSONDecoder().decode(Command.self, from: Data(line.utf8)) else {
            return
        }
        switch command.command {
        case "launch":
            guard let slot = command.slot, let request = command.request else { return }
            launch(slot: slot, request: request)
        case "capture":
            guard let enabled = command.enabled else { return }
            if enabled && !capture {
                reader.reloadSources()
                initialScan = true
            }
            capture = enabled
            preferences.set(enabled, forKey: "MirrorNotifications")
            if enabled && !AXIsProcessTrusted() {
                AXIsProcessTrustedWithOptions(["AXTrustedCheckOptionPrompt": true] as CFDictionary)
            }
            if !enabled { clear(all: true) }
            reportSettings(force: true)
        case "preview":
            guard let enabled = command.enabled else { return }
            preview = enabled
            preferences.set(enabled, forKey: "ShowNotificationPreview")
            if !enabled { clear() }
            reportSettings(force: true)
        default:
            break
        }
    }

    private func launch(slot: Int, request: Int) {
        guard shortcuts.indices.contains(slot), let url = shortcuts[slot].installedURL else {
            emit(["kind": "launch", "slot": slot, "request": request, "result": 1])
            return
        }
        let configuration = NSWorkspace.OpenConfiguration()
        configuration.activates = true
        configuration.createsNewApplicationInstance = false
        NSWorkspace.shared.openApplication(at: url, configuration: configuration) { app, error in
            DispatchQueue.main.async {
                emit(["kind": "launch", "slot": slot, "request": request,
                      "result": app != nil && error == nil ? 0 : 2])
            }
        }
    }
}

private struct Command: Decodable {
    let command: String
    let enabled: Bool?
    let slot: Int?
    let request: Int?
}

if CommandLine.arguments.contains("--inventory") {
    emit(["installed": shortcuts.map { $0.installedURL.flatMap { Bundle(url: $0)?.bundleIdentifier } ?? "" }])
    exit(0)
}

private let station = Station()
station.start()
DispatchQueue.global(qos: .userInitiated).async {
    while let line = readLine() {
        DispatchQueue.main.async { station.execute(line) }
    }
    DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) { exit(0) }
}
RunLoop.main.run()
