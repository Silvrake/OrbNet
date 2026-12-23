import Foundation
import Security
import SystemConfiguration

// Runs as the console user. SystemConfiguration owns the authorization prompt.
typealias Settings = [String: Any]
let backup = URL(fileURLWithPath: "clash/proxy-restore.plist")
let keys = ["HTTPEnable","HTTPProxy","HTTPPort","HTTPSEnable","HTTPSProxy","HTTPSPort",
            "SOCKSEnable","SOCKSProxy","SOCKSPort","ExceptionsList","ExcludeSimpleHostnames",
            "ProxyAutoConfigEnable","ProxyAutoDiscoveryEnable"]

func owned(_ settings: Settings) -> Settings {
    settings.filter { keys.contains($0.key) }
}

func merge(_ current: Settings, _ values: Settings) -> Settings {
    var result = current
    for key in keys { result[key] = values[key] }
    return result
}

func settings(port: Int, bypass: [String], previous: Settings) -> Settings {
    var values: Settings = ["ExcludeSimpleHostnames":1, "ProxyAutoConfigEnable":0, "ProxyAutoDiscoveryEnable":0]
    for name in ["HTTP", "HTTPS", "SOCKS"] {
        values[name + "Enable"] = 1
        values[name + "Proxy"] = "127.0.0.1"
        values[name + "Port"] = port
    }
    var exceptions = previous["ExceptionsList"] as? [String] ?? []
    for entry in ["localhost","127.0.0.0/8","::1","*.local","10.0.0.0/8","172.16.0.0/12","192.168.0.0/16"] + bypass {
        if !exceptions.contains(entry) { exceptions.append(entry) }
    }
    values["ExceptionsList"] = exceptions
    return values
}

func primaryService() -> String? {
    guard let store = SCDynamicStoreCreate(nil, "OrbNet" as CFString, nil, nil) else { return nil }
    for family in ["IPv4", "IPv6"] {
        let key = "State:/Network/Global/" + family
        if let info = SCDynamicStoreCopyValue(store, key as CFString) as? Settings,
           let id = info["PrimaryService"] as? String { return id }
    }
    return nil
}

func update(_ action: String, _ bypass: [String]) throws -> Bool {
    let restore = action == "restore"
    let exists = FileManager.default.fileExists(atPath: backup.path)
    if restore && !exists { return true }
    var saved: Settings = [:]
    if exists {
        guard let record = try PropertyListSerialization.propertyList(from: Data(contentsOf: backup),
                options: [], format: nil) as? Settings, record["service"] is String,
                record["before"] is Settings, record["after"] is Settings else { return false }
        saved = record
    }
    guard let id = (saved["service"] as? String) ?? primaryService() else { return false }
    var auth: AuthorizationRef?
    guard AuthorizationCreate(nil, nil, [], &auth) == errAuthorizationSuccess, let authorization = auth else { return false }
    defer { AuthorizationFree(authorization, []) }
    guard let prefs = SCPreferencesCreateWithAuthorization(nil, "OrbNet" as CFString, nil, authorization),
          SCPreferencesLock(prefs, false) else { return false }
    defer { SCPreferencesUnlock(prefs) }
    guard let service = SCNetworkServiceCopy(prefs, id as CFString),
          let proto = SCNetworkServiceCopyProtocol(service, kSCNetworkProtocolTypeProxies) else { return false }
    let current = SCNetworkProtocolGetConfiguration(proto) as? Settings ?? [:]
    let before = saved["before"] as? Settings ?? owned(current)
    if let after = saved["after"] as? Settings, !NSDictionary(dictionary: owned(current)).isEqual(to: after) {
        // Another proxy or the user changed this service. Do not overwrite it.
        if restore { try FileManager.default.removeItem(at: backup) }
        return restore
    }
    let next: Settings
    if restore { next = before }
    else {
        guard let port = Int(action), (1024...65535).contains(port) else { return false }
        next = settings(port: port, bypass: bypass, previous: before)
        if NSDictionary(dictionary: owned(current)).isEqual(to: next) { return true }
        let record: Settings = ["service":id, "before":before, "after":next]
        try PropertyListSerialization.data(fromPropertyList: record, format: .binary, options: 0)
            .write(to: backup, options: .atomic)
    }
    guard SCNetworkProtocolSetConfiguration(proto, merge(current, next) as CFDictionary),
          SCPreferencesCommitChanges(prefs) else {
        if !restore {
            if exists {
                try PropertyListSerialization.data(fromPropertyList: saved, format: .binary, options: 0)
                    .write(to: backup, options: .atomic)
            } else { try FileManager.default.removeItem(at: backup) }
        }
        return false
    }
    guard SCPreferencesApplyChanges(prefs) else { return false }
    if restore { try FileManager.default.removeItem(at: backup) }
    return true
}

umask(0o077)
let args = CommandLine.arguments
guard args.count >= 2 else { exit(2) }
if args[1] == "--selftest" {
    let original: Settings = ["HTTPEnable": 0, "ExceptionsList":["custom.local"], "Other":42]
    let next = settings(port:7892, bypass:["100.96.0.0/16"], previous:original)
    let applied = merge(original, next)
    precondition(applied["HTTPSPort"] as? Int == 7892)
    precondition((applied["ExceptionsList"] as? [String])?.contains("custom.local") == true)
    precondition(NSDictionary(dictionary:merge(applied, owned(original))).isEqual(to:original))
    exit(0)
}
do { exit(try update(args[1], Array(args.dropFirst(2))) ? 0 : 1) }
catch { exit(1) }
