#!/bin/bash
# Usage Buddy helper installer for macOS.
#
#   bash install.sh              install (or update) the helper
#   bash install.sh --uninstall  remove it again
#
# It builds a small background app from the source code inside this file,
# puts it in ~/Applications, and sets it to start when you log in. Nothing
# needs an administrator password.
#
# The helper reads the sign-ins that Claude Code and Codex already keep on
# this Mac, asks Anthropic and OpenAI how much of your usage limits is used,
# and sends those percentages to the Usage Buddy gadget over Bluetooth.

set -euo pipefail

# Everything runs inside main(), called on the last line, so the shell has
# read the whole file before it does anything. That matters when this file is
# piped in from a download or run straight off the gadget's USB drive.
main() {

APP_NAME="UsageBuddy"
BUNDLE_ID="com.usagebuddy.helper"
APP_DIR="$HOME/Applications/$APP_NAME.app"
BIN="$APP_DIR/Contents/MacOS/$APP_NAME"
AGENT="$HOME/Library/LaunchAgents/$BUNDLE_ID.plist"
LOG="$HOME/Library/Logs/$APP_NAME.log"

if [[ "$(uname)" != "Darwin" ]]; then
  echo "This installer is for macOS."
  exit 1
fi

stop_helper() {
  launchctl bootout "gui/$(id -u)/$BUNDLE_ID" >/dev/null 2>&1 \
    || launchctl unload "$AGENT" >/dev/null 2>&1 \
    || true
}

if [[ "${1:-}" == "--uninstall" ]]; then
  stop_helper
  rm -f "$AGENT" "$LOG"
  rm -rf "$APP_DIR"
  echo "Usage Buddy helper removed."
  echo "The gadget keeps its last numbers until it restarts. To put it back in"
  echo "demo mode, hold both of its buttons for four seconds."
  exit 0
fi

# The Swift compiler comes with Apple's free Command Line Tools.
if ! xcode-select -p >/dev/null 2>&1 || ! xcrun --find swiftc >/dev/null 2>&1; then
  echo "This needs Apple's Command Line Tools (free, a one-time download)."
  echo "A window should open now. Click Install, wait until it finishes,"
  echo "then run this installer again."
  xcode-select --install >/dev/null 2>&1 || true
  exit 1
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

cat > "$WORK/main.swift" <<'SWIFT_SOURCE_END'
// Usage Buddy helper for macOS.
//
// Reads how much of the Claude and OpenAI (Codex) usage limits are used, with
// the sign-ins that Claude Code and the Codex CLI already keep on this Mac,
// and sends the numbers to the Usage Buddy gadget over Bluetooth.
//
// What it touches:
//   - Claude Code's sign-in: Keychain item "Claude Code-credentials"
//     (or ~/.claude/.credentials.json). Read only, never changed or renewed.
//   - Codex's sign-in: ~/.codex/auth.json. Read only.
//   - https://api.anthropic.com/api/oauth/usage and
//     https://chatgpt.com/backend-api/wham/usage, the same usage pages the
//     two tools read themselves. These are not documented public APIs.
//   - The gadget, which only ever receives percentages and reset times.
//
// Run with --once to print what it finds and quit.

import CoreBluetooth
import Foundation

let helperVersion = "1.0"
let userAgent = "UsageBuddy/\(helperVersion)"

// Must match firmware/src/config.h.
let serviceUUID = CBUUID(string: "A3C10001-CC9C-40AE-BC85-AB6BD2250827")
let rxUUID = CBUUID(string: "A3C10002-CC9C-40AE-BC85-AB6BD2250827")

let claudeUsageURL = "https://api.anthropic.com/api/oauth/usage"
let codexUsageURL = "https://chatgpt.com/backend-api/wham/usage"

let claudePollSeconds: TimeInterval = 180
let codexPollSeconds: TimeInterval = 300
let resendSeconds: TimeInterval = 60

let logDateFormatter: DateFormatter = {
    let formatter = DateFormatter()
    formatter.dateFormat = "yyyy-MM-dd HH:mm:ss"
    return formatter
}()

let urlSession: URLSession = {
    let config = URLSessionConfiguration.ephemeral
    config.timeoutIntervalForRequest = 30
    config.timeoutIntervalForResource = 45
    return URLSession(configuration: config)
}()

func logLine(_ message: String) {
    print("\(logDateFormatter.string(from: Date())) \(message)")
    fflush(stdout)
}

// MARK: - Readings

/// One account's numbers. A percent of -1 means the plan has no such window;
/// a reset time of 0 means unknown, or the window has not started.
struct Reading {
    var session: Int
    var sessionReset: Int
    var week: Int
    var weekReset: Int
    var fetchedAt: Date
}

enum FetchResult {
    case ok(Reading)
    case noLogin
    case signIn(String)
    case failed(String, retryAfter: TimeInterval?)
}

/// The "st" value the gadget understands (firmware/src/model.h).
enum ProviderStatus: Int {
    case absent = 0
    case live = 1
    case signIn = 2
    case unavailable = 3
}

func percentText(_ value: Int) -> String {
    return value < 0 ? "none" : "\(value)%"
}

// MARK: - Small helpers

func number(_ value: Any?) -> Double? {
    if let n = value as? NSNumber { return n.doubleValue }
    if let s = value as? String { return Double(s) }
    return nil
}

func jsonObject(_ data: Data) -> [String: Any]? {
    return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
}

func parseISODate(_ string: String?) -> Date? {
    guard var text = string, !text.isEmpty else { return nil }
    // Drop fractional seconds, which the formatter is picky about.
    if let fraction = text.range(of: #"\.\d+"#, options: .regularExpression) {
        text.removeSubrange(fraction)
    }
    let formatter = ISO8601DateFormatter()
    formatter.formatOptions = [.withInternetDateTime]
    return formatter.date(from: text)
}

final class ResultBox<T>: @unchecked Sendable {
    var value: T?
}

struct HTTPResult {
    let status: Int
    let body: Data
    let retryAfter: String?
}

/// A blocking GET. Call it off the main thread.
func httpGet(_ urlString: String, headers: [String: String]) -> HTTPResult? {
    guard let url = URL(string: urlString) else { return nil }
    var request = URLRequest(url: url)
    request.httpMethod = "GET"
    request.cachePolicy = .reloadIgnoringLocalCacheData
    for (name, value) in headers {
        request.setValue(value, forHTTPHeaderField: name)
    }
    let done = DispatchSemaphore(value: 0)
    let box = ResultBox<HTTPResult>()
    let task = urlSession.dataTask(with: request) { data, response, _ in
        if let http = response as? HTTPURLResponse {
            box.value = HTTPResult(status: http.statusCode,
                                   body: data ?? Data(),
                                   retryAfter: http.value(forHTTPHeaderField: "Retry-After"))
        }
        done.signal()
    }
    task.resume()
    done.wait()
    return box.value
}

func runTool(_ path: String, _ arguments: [String]) -> String? {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: path)
    process.arguments = arguments
    let output = Pipe()
    process.standardOutput = output
    process.standardError = FileHandle.nullDevice
    process.standardInput = FileHandle.nullDevice
    do {
        try process.run()
    } catch {
        return nil
    }
    let data = output.fileHandleForReading.readDataToEndOfFile()
    process.waitUntilExit()
    guard process.terminationStatus == 0 else { return nil }
    return String(data: data, encoding: .utf8)
}

// MARK: - Claude

struct ClaudeToken {
    let access: String
    let expiresAtMs: Double?

    func expired(_ now: Date) -> Bool {
        guard let ms = expiresAtMs else { return false }
        return ms / 1000 <= now.timeIntervalSince1970 + 60
    }
}

func parseClaudeCredentials(_ text: String) -> ClaudeToken? {
    guard let data = text.data(using: .utf8), let root = jsonObject(data) else { return nil }
    let object = (root["claudeAiOauth"] as? [String: Any]) ?? root
    guard let access = object["accessToken"] as? String, !access.isEmpty else { return nil }
    return ClaudeToken(access: access, expiresAtMs: number(object["expiresAt"]))
}

/// `security -w` prints a secret with unusual bytes as one long hex string.
func decodeKeychainOutput(_ raw: String) -> String {
    let text = raw.trimmingCharacters(in: .whitespacesAndNewlines)
    let hexDigits = CharacterSet(charactersIn: "0123456789abcdefABCDEF")
    guard !text.isEmpty, text.count % 2 == 0,
          text.unicodeScalars.allSatisfy({ hexDigits.contains($0) }) else { return text }
    var bytes = [UInt8]()
    bytes.reserveCapacity(text.count / 2)
    var index = text.startIndex
    while index < text.endIndex {
        let next = text.index(index, offsetBy: 2)
        guard let byte = UInt8(text[index..<next], radix: 16) else { return text }
        bytes.append(byte)
        index = next
    }
    return String(bytes: bytes, encoding: .utf8) ?? text
}

func claudeKeychainToken() -> ClaudeToken? {
    let service = "Claude Code-credentials"
    let attempts = [
        ["find-generic-password", "-a", NSUserName(), "-w", "-s", service],
        ["find-generic-password", "-w", "-s", service],
    ]
    for arguments in attempts {
        if let output = runTool("/usr/bin/security", arguments),
           let token = parseClaudeCredentials(decodeKeychainOutput(output)) {
            return token
        }
    }
    return nil
}

func claudeFileToken() -> ClaudeToken? {
    let path = NSHomeDirectory() + "/.claude/.credentials.json"
    guard let text = try? String(contentsOfFile: path, encoding: .utf8) else { return nil }
    return parseClaudeCredentials(text)
}

func readClaudeToken(now: Date) -> ClaudeToken? {
    let found = [claudeKeychainToken(), claudeFileToken()].compactMap { $0 }
    return found.first(where: { !$0.expired(now) }) ?? found.first
}

func parseClaudeUsage(_ data: Data, now: Date) -> Reading? {
    guard let root = jsonObject(data) else { return nil }

    func window(_ key: String) -> (percent: Int, reset: Int)? {
        guard let object = root[key] as? [String: Any],
              let used = number(object["utilization"]) else { return nil }
        let reset = parseISODate(object["resets_at"] as? String).map { Int($0.timeIntervalSince1970) } ?? 0
        return (max(0, Int(used.rounded())), reset)
    }

    let session = window("five_hour")
    let week = window("seven_day")
    if session == nil && week == nil { return nil }

    var reading = Reading(session: -1, sessionReset: 0, week: -1, weekReset: 0, fetchedAt: now)
    if let session = session {
        // A 5-hour window whose reset has passed (or that has none) is not running.
        if session.reset > Int(now.timeIntervalSince1970) {
            reading.session = session.percent
            reading.sessionReset = session.reset
        } else {
            reading.session = 0
        }
    }
    if let week = week {
        reading.week = week.percent
        reading.weekReset = week.reset
    }
    return reading
}

func fetchClaude() -> FetchResult {
    let now = Date()
    guard let token = readClaudeToken(now: now) else { return .noLogin }
    if token.expired(now) {
        return .signIn("the saved Claude Code sign-in has run out; use Claude Code once to renew it")
    }
    let headers = [
        "Authorization": "Bearer \(token.access)",
        "anthropic-beta": "oauth-2025-04-20",
        "Accept": "application/json",
        "User-Agent": userAgent,
    ]
    guard let response = httpGet(claudeUsageURL, headers: headers) else {
        return .failed("no connection", retryAfter: nil)
    }
    switch response.status {
    case 200..<300:
        if let reading = parseClaudeUsage(response.body, now: now) { return .ok(reading) }
        return .failed("the answer had no session or weekly limit in it", retryAfter: nil)
    case 401, 403:
        return .signIn("the sign-in was refused; use Claude Code once to renew it")
    case 429:
        return .failed("asked to slow down", retryAfter: response.retryAfter.flatMap { TimeInterval($0) })
    default:
        return .failed("HTTP \(response.status)", retryAfter: nil)
    }
}

// MARK: - OpenAI (Codex)

struct CodexAuth {
    let access: String
    let accountId: String?
    let expiresAt: Double?

    func expired(_ now: Date) -> Bool {
        guard let seconds = expiresAt else { return false }
        return seconds <= now.timeIntervalSince1970 + 60
    }
}

/// The "exp" claim of a JWT, read without checking the signature.
func jwtExpiry(_ token: String) -> Double? {
    let parts = token.split(separator: ".")
    guard parts.count >= 2 else { return nil }
    var base64 = String(parts[1])
        .replacingOccurrences(of: "-", with: "+")
        .replacingOccurrences(of: "_", with: "/")
    while base64.count % 4 != 0 { base64 += "=" }
    guard let data = Data(base64Encoded: base64), let object = jsonObject(data) else { return nil }
    return number(object["exp"])
}

func readCodexAuth() -> CodexAuth? {
    var home = NSHomeDirectory() + "/.codex"
    if let custom = ProcessInfo.processInfo.environment["CODEX_HOME"], !custom.isEmpty {
        home = NSString(string: custom).expandingTildeInPath
    }
    guard let data = FileManager.default.contents(atPath: home + "/auth.json"),
          let root = jsonObject(data),
          let tokens = root["tokens"] as? [String: Any],
          let access = tokens["access_token"] as? String, !access.isEmpty else { return nil }
    var accountId = tokens["account_id"] as? String
    if accountId?.isEmpty == true { accountId = nil }
    return CodexAuth(access: access, accountId: accountId, expiresAt: jwtExpiry(access))
}

func parseCodexUsage(_ data: Data, now: Date) -> Reading? {
    guard let root = jsonObject(data),
          let limit = root["rate_limit"] as? [String: Any] else { return nil }

    var reading = Reading(session: -1, sessionReset: 0, week: -1, weekReset: 0, fetchedAt: now)
    var found = false
    // The two slots are positional: a weekly-only plan puts its week in the
    // first one. Tell them apart by length.
    for slot in ["primary_window", "secondary_window"] {
        guard let object = limit[slot] as? [String: Any],
              let length = number(object["limit_window_seconds"]),
              let used = number(object["used_percent"]) else { continue }
        var reset = 0
        if let at = number(object["reset_at"]) {
            reset = Int(at)
        } else if let after = number(object["reset_after_seconds"]) {
            reset = Int(now.timeIntervalSince1970 + after)
        }
        let percent = max(0, Int(used.rounded()))
        switch Int(length) {
        case 14_400...21_600:  // about 5 hours
            reading.session = percent
            reading.sessionReset = reset
            found = true
        case 518_400...691_200:  // about 7 days
            reading.week = percent
            reading.weekReset = reset
            found = true
        default:
            break
        }
    }
    return found ? reading : nil
}

func fetchCodex() -> FetchResult {
    let now = Date()
    guard let auth = readCodexAuth() else { return .noLogin }
    if auth.expired(now) {
        return .signIn("the saved Codex sign-in has run out; use Codex once to renew it")
    }
    var headers = [
        "Authorization": "Bearer \(auth.access)",
        "Accept": "application/json",
        "User-Agent": userAgent,
    ]
    if let accountId = auth.accountId {
        headers["ChatGPT-Account-Id"] = accountId
    }
    guard let response = httpGet(codexUsageURL, headers: headers) else {
        return .failed("no connection", retryAfter: nil)
    }
    switch response.status {
    case 200..<300:
        if let reading = parseCodexUsage(response.body, now: now) { return .ok(reading) }
        return .failed("the answer had no session or weekly limit in it", retryAfter: nil)
    case 401, 403:
        return .signIn("the sign-in was refused; use Codex once to renew it")
    case 429:
        return .failed("asked to slow down", retryAfter: response.retryAfter.flatMap { TimeInterval($0) })
    default:
        return .failed("HTTP \(response.status)", retryAfter: nil)
    }
}

// MARK: - Bluetooth link to the gadget

final class Link: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    private var manager: CBCentralManager!
    private var gadget: CBPeripheral?
    private var rx: CBCharacteristic?
    private var attempt = 0
    private var lastWriteError = ""

    /// Called on the main queue each time the gadget becomes writable.
    var onReady: (() -> Void)?

    var isReady: Bool {
        return rx != nil && gadget?.state == .connected
    }

    func start() {
        manager = CBCentralManager(delegate: self, queue: nil)
    }

    /// Sends one message. The gadget reassembles the pieces up to the newline.
    func send(_ data: Data) {
        guard let gadget = gadget, let rx = rx, gadget.state == .connected else { return }
        var offset = 0
        while offset < data.count {
            let end = min(offset + 100, data.count)
            gadget.writeValue(data.subdata(in: offset..<end), for: rx, type: .withResponse)
            offset = end
        }
    }

    private func look() {
        guard manager.state == .poweredOn, gadget == nil else { return }
        if let known = manager.retrieveConnectedPeripherals(withServices: [serviceUUID]).first {
            connect(known)
            return
        }
        if !manager.isScanning {
            manager.scanForPeripherals(withServices: [serviceUUID], options: nil)
        }
    }

    private func connect(_ peripheral: CBPeripheral) {
        manager.stopScan()
        gadget = peripheral
        peripheral.delegate = self
        attempt += 1
        let thisAttempt = attempt
        manager.connect(peripheral, options: nil)
        // A connection request never times out by itself.
        DispatchQueue.main.asyncAfter(deadline: .now() + 20) { [weak self] in
            guard let self = self, self.attempt == thisAttempt, !self.isReady else { return }
            logLine("Connecting took too long; starting over")
            self.startOver()
        }
    }

    private func startOver() {
        if let peripheral = gadget, manager.state == .poweredOn, peripheral.state != .disconnected {
            manager.cancelPeripheralConnection(peripheral)
        }
        gadget = nil
        rx = nil
        attempt += 1
        DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in
            self?.look()
        }
    }

    // CBCentralManagerDelegate

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        switch central.state {
        case .poweredOn:
            logLine("Bluetooth is on; looking for the gadget")
            look()
        case .unauthorized:
            logLine("Not allowed to use Bluetooth. Turn on UsageBuddy in System Settings > Privacy & Security > Bluetooth.")
        case .poweredOff:
            logLine("Bluetooth is off")
            gadget = nil
            rx = nil
        case .unsupported:
            logLine("This Mac has no Bluetooth LE")
        default:
            gadget = nil
            rx = nil
        }
    }

    func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        guard gadget == nil else { return }
        logLine("Found \(peripheral.name ?? "the gadget")")
        connect(peripheral)
    }

    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        guard peripheral === gadget else { return }
        peripheral.discoverServices([serviceUUID])
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        guard peripheral === gadget else { return }
        logLine("Could not connect: \(error?.localizedDescription ?? "unknown reason")")
        startOver()
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral,
                        error: Error?) {
        guard peripheral === gadget else { return }
        logLine("Gadget disconnected; looking for it again")
        startOver()
    }

    // CBPeripheralDelegate

    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard peripheral === gadget else { return }
        guard let service = peripheral.services?.first(where: { $0.uuid == serviceUUID }) else {
            logLine("The gadget did not offer the expected service")
            startOver()
            return
        }
        peripheral.discoverCharacteristics([rxUUID], for: service)
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService,
                    error: Error?) {
        guard peripheral === gadget else { return }
        guard let characteristic = service.characteristics?.first(where: { $0.uuid == rxUUID }) else {
            logLine("The gadget did not offer the expected characteristic")
            startOver()
            return
        }
        rx = characteristic
        lastWriteError = ""
        logLine("Gadget connected")
        onReady?()
    }

    func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic,
                    error: Error?) {
        guard let error = error else { return }
        let text = error.localizedDescription
        if text != lastWriteError {
            lastWriteError = text
            logLine("Sending to the gadget failed: \(text)")
        }
    }
}

// MARK: - Polling and sending

final class Provider {
    let key: String  // "c" or "o" in the message
    let name: String
    let interval: TimeInterval
    let fetch: () -> FetchResult

    var polled = false
    var status = ProviderStatus.unavailable
    var reading: Reading?
    var nextPoll = Date.distantPast
    var inFlight = false
    var failures = 0
    var lastNote = ""

    init(key: String, name: String, interval: TimeInterval, fetch: @escaping () -> FetchResult) {
        self.key = key
        self.name = name
        self.interval = interval
        self.fetch = fetch
    }
}

final class Engine {
    private let link = Link()
    private let providers = [
        Provider(key: "c", name: "Claude", interval: claudePollSeconds, fetch: fetchClaude),
        Provider(key: "o", name: "OpenAI", interval: codexPollSeconds, fetch: fetchCodex),
    ]
    private var lastSend = Date.distantPast
    private var timer: Timer?

    func start() {
        link.onReady = { [weak self] in
            self?.lastSend = Date.distantPast
            self?.tick()
        }
        link.start()
        timer = Timer.scheduledTimer(withTimeInterval: 15, repeats: true) { [weak self] _ in
            self?.tick()
        }
    }

    /// Runs on the main queue. Nothing is fetched while the gadget is away.
    private func tick() {
        guard link.isReady else { return }
        let now = Date()
        for provider in providers where !provider.inFlight && now >= provider.nextPoll {
            poll(provider)
        }
        if now.timeIntervalSince(lastSend) >= resendSeconds {
            send()
        }
    }

    private func poll(_ provider: Provider) {
        provider.inFlight = true
        let fetch = provider.fetch
        DispatchQueue.global(qos: .utility).async { [weak self] in
            let result = fetch()
            DispatchQueue.main.async { [weak self] in
                provider.inFlight = false
                self?.apply(result, to: provider)
                self?.send()
            }
        }
    }

    private func apply(_ result: FetchResult, to provider: Provider) {
        let now = Date()
        provider.polled = true
        let note: String
        switch result {
        case .ok(let reading):
            provider.status = .live
            provider.reading = reading
            provider.failures = 0
            provider.nextPoll = now.addingTimeInterval(provider.interval)
            note = "\(provider.name): reading usage"
        case .noLogin:
            provider.status = .absent
            provider.reading = nil
            provider.failures = 0
            provider.nextPoll = now.addingTimeInterval(120)
            note = "\(provider.name): no sign-in found on this Mac; its page stays in demo mode"
        case .signIn(let why):
            provider.status = .signIn
            provider.failures = 0
            provider.nextPoll = now.addingTimeInterval(120)
            note = "\(provider.name): \(why)"
        case .failed(let why, let retryAfter):
            provider.failures += 1
            let wait = max(retryAfter ?? 0, min(600 * Double(provider.failures), 1800))
            provider.status = provider.reading != nil ? .live : .unavailable
            provider.nextPoll = now.addingTimeInterval(wait)
            note = "\(provider.name): could not read usage (\(why)); will retry"
        }
        if note != provider.lastNote {
            provider.lastNote = note
            logLine(note)
        }
    }

    private func message() -> Data? {
        let now = Date()
        var root: [String: Any] = ["v": 1, "now": Int(now.timeIntervalSince1970)]
        var hasEntries = false
        for provider in providers where provider.polled {
            var entry: [String: Any] = ["st": provider.status.rawValue]
            if let reading = provider.reading, provider.status != .absent {
                entry["s"] = reading.session
                entry["sr"] = reading.sessionReset
                entry["w"] = reading.week
                entry["wr"] = reading.weekReset
                entry["a"] = max(0, Int(now.timeIntervalSince(reading.fetchedAt)))
            }
            root[provider.key] = entry
            hasEntries = true
        }
        guard hasEntries, var data = try? JSONSerialization.data(withJSONObject: root) else { return nil }
        data.append(0x0A)  // newline ends the message
        return data
    }

    private func send() {
        guard link.isReady, let data = message() else { return }
        link.send(data)
        lastSend = Date()
    }
}

// MARK: - Start

func describe(_ name: String, _ result: FetchResult) {
    switch result {
    case .ok(let reading):
        print("\(name): connected. Session \(percentText(reading.session)), week \(percentText(reading.week)).")
    case .noLogin:
        print("\(name): no sign-in found on this Mac. Its page will stay in demo mode.")
    case .signIn(let why):
        print("\(name): \(why).")
    case .failed(let why, _):
        print("\(name): could not read usage right now (\(why)). The helper will keep trying.")
    }
}

setvbuf(stdout, nil, _IOLBF, 0)

if CommandLine.arguments.contains("--version") {
    print(helperVersion)
    exit(0)
}

if CommandLine.arguments.contains("--once") {
    describe("Claude", fetchClaude())
    describe("OpenAI", fetchCodex())
    exit(0)
}

logLine("UsageBuddy helper \(helperVersion) started")
let engine = Engine()
engine.start()
RunLoop.main.run()
SWIFT_SOURCE_END

echo "Building the helper (about half a minute)..."
if ! xcrun swiftc -O -swift-version 5 -o "$WORK/$APP_NAME" "$WORK/main.swift" 2> "$WORK/build.log"; then
  echo "The build failed. Details:"
  cat "$WORK/build.log"
  exit 1
fi

stop_helper
rm -rf "$APP_DIR"
mkdir -p "$APP_DIR/Contents/MacOS" "$HOME/Library/LaunchAgents" "$HOME/Library/Logs"
cp "$WORK/$APP_NAME" "$BIN"

# An app bundle, not a bare program: macOS only lets a background program use
# Bluetooth if its bundle says why it wants to.
cat > "$APP_DIR/Contents/Info.plist" <<PLIST_END
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleIdentifier</key>
    <string>$BUNDLE_ID</string>
    <key>CFBundleName</key>
    <string>$APP_NAME</string>
    <key>CFBundleExecutable</key>
    <string>$APP_NAME</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>1.0</string>
    <key>CFBundleVersion</key>
    <string>1.0</string>
    <key>LSMinimumSystemVersion</key>
    <string>11.0</string>
    <key>LSUIElement</key>
    <true/>
    <key>NSBluetoothAlwaysUsageDescription</key>
    <string>UsageBuddy sends your Claude and OpenAI usage numbers to your Usage Buddy gadget over Bluetooth.</string>
</dict>
</plist>
PLIST_END
plutil -lint "$APP_DIR/Contents/Info.plist" >/dev/null
if ! codesign --force --sign - "$APP_DIR" >/dev/null 2>&1; then
  echo "Could not sign the helper app (codesign failed)."
  exit 1
fi

cat > "$AGENT" <<AGENT_END
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>$BUNDLE_ID</string>
    <key>ProgramArguments</key>
    <array>
        <string>$BIN</string>
    </array>
    <key>RunAtLoad</key>
    <true/>
    <key>KeepAlive</key>
    <dict>
        <key>SuccessfulExit</key>
        <false/>
    </dict>
    <key>ThrottleInterval</key>
    <integer>10</integer>
    <key>StandardOutPath</key>
    <string>$LOG</string>
    <key>StandardErrorPath</key>
    <string>$LOG</string>
</dict>
</plist>
AGENT_END
plutil -lint "$AGENT" >/dev/null

echo
echo "Checking your accounts (macOS may ask to use the keychain; choose Always Allow):"
"$BIN" --once || true

launchctl bootstrap "gui/$(id -u)" "$AGENT" >/dev/null 2>&1 || launchctl load -w "$AGENT"

echo
echo "Done. The helper is running and will start by itself when you log in."
echo
echo "  1. macOS now asks whether UsageBuddy may use Bluetooth: click Allow."
echo "  2. Switch the gadget on and keep it near this Mac."
echo "  3. Within a minute the DEMO tag disappears and your own numbers show."
echo
echo "If nothing happens, look at the log:  cat \"$LOG\""
echo "To remove the helper later, download install.sh and run:"
echo "  bash install.sh --uninstall"

# Run from the gadget's own USB drive: eject it once this script has ended,
# so unplugging the gadget later does not bring up a warning.
case "${BASH_SOURCE[0]:-}" in
  /Volumes/*)
    drive="$(printf '%s' "${BASH_SOURCE[0]}" | cut -d/ -f1-3)"
    nohup sh -c "sleep 3; diskutil eject '$drive'" >/dev/null 2>&1 &
    ;;
esac

}

main "$@"
