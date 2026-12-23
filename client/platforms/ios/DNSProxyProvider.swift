import Foundation
import Network
import NetworkExtension

/// Pass-through DNS proxy.
///
/// Phase 1 of domain-based split tunneling: it must prove two things on a real
/// device before any routing logic is worth writing.
///
/// 1. iOS starts a DNS-proxy extension while our packet tunnel is already up
///    (both providers active at once is the part that has conflicting reports).
/// 2. Every DNS query the system produces passes through `handleNewFlow`, and
///    the answers we write back are accepted by the requesting app.
///
/// It therefore forwards every query to an upstream resolver unchanged and logs
/// the queried name. No classification, no fake-IP, no route updates.
final class DNSProxyProvider: NEDNSProxyProvider {
    private let queue = DispatchQueue(label: "org.frkn.dopamine.dnsproxy")

    /// Upstream resolvers, in order of preference. Configured by the app through
    /// the App Group defaults key `dnsProxyUpstream`, as a comma-separated list.
    /// `NEDNSProxyProvider` exposes no `protocolConfiguration`, so the App Group
    /// is the only channel the containing app and this extension share.
    private var upstreams: [String] = ["1.1.1.1", "8.8.8.8"]

    private var activeFlows = 0
    private let flowLock = NSLock()

    /// Preset domains for this connection, handed over through the App Group.
    private var presetDomains: [String] = []
    /// "include" = those names go through the VPN, "exclude" = around it.
    private var domainsSide = ""
    /// Modification time of the preset file the current list came from.
    private var presetsFileMtime: Date?
    /// CNAME target -> the matched preset name that produced it. A matched name
    /// often answers with a CNAME on someone else's domain (pbs.twimg.com ->
    /// pbs.twimg.com.cdn.cloudflare.net); the app then resolves that target on
    /// its own, and by name it is not a subdomain of the preset, so without this
    /// map its addresses never reach the tunnel and images stop loading.
    private var trustedCnameTargets: [String: String] = [:]

    override func startProxy(options: [String: Any]? = nil,
                             completionHandler: @escaping (Error?) -> Void) {
        let defaults = UserDefaults(suiteName: "group.org.frkn.dopamine")

        if let configured = defaults?.string(forKey: "dnsProxyUpstream") {
            let parsed = configured.split(separator: ",")
                .map { $0.trimmingCharacters(in: .whitespaces) }
                .filter { !$0.isEmpty }
            if !parsed.isEmpty {
                upstreams = parsed
            }
        }

        if let stored = defaults?.stringArray(forKey: "dnsProxyDomains") {
            presetDomains = stored
        }
        domainsSide = defaults?.string(forKey: "dnsProxyDomainsSide") ?? ""

        // The file is the authoritative copy: the app rewrites it on every
        // connect, while this extension may stay alive across reconnects.
        self.refreshPresets()

        self.nlog("startProxy upstreams=\(upstreams.joined(separator: ",")) "
                  + "presets=\(presetDomains.count) side=\(domainsSide.isEmpty ? "none" : domainsSide)")
        completionHandler(nil)
    }

    /// Re-reads the preset list when the app has rewritten it.
    ///
    /// UserDefaults is cached per process, so a long-lived extension would keep
    /// the list it saw at start-up — measured: the app enabled the proxy once,
    /// the user then switched presets, reconnected, and the extension still
    /// classified everything as "no-presets". The file's modification time is
    /// the cheap invalidation signal.
    private func refreshPresets() {
        guard let container = FileManager.default
            .containerURL(forSecurityApplicationGroupIdentifier: "group.org.frkn.dopamine") else {
            return
        }

        let url = container.appendingPathComponent("dnsPresets.json")
        let attributes = try? FileManager.default.attributesOfItem(atPath: url.path)
        let modified = attributes?[.modificationDate] as? Date

        if let modified, modified == presetsFileMtime {
            return
        }

        guard let data = try? Data(contentsOf: url),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return
        }

        presetsFileMtime = modified
        presetDomains = (json["domains"] as? [String]) ?? []
        domainsSide = (json["side"] as? String) ?? ""

        self.nlog("presets refreshed from file: count=\(presetDomains.count) "
                  + "side=\(domainsSide.isEmpty ? "none" : domainsSide)")
    }

    override func stopProxy(with reason: NEProviderStopReason,
                            completionHandler: @escaping () -> Void) {
        self.nlog("stopProxy reason=\(reason.rawValue)")
        completionHandler()
    }

    override func handleNewFlow(_ flow: NEAppProxyFlow) -> Bool {
        if let udpFlow = flow as? NEAppProxyUDPFlow {
            self.handleUDP(udpFlow)
            return true
        }

        if let tcpFlow = flow as? NEAppProxyTCPFlow {
            self.handleTCP(tcpFlow)
            return true
        }

        self.nlog("handleNewFlow unsupported flow type=\(type(of: flow))")
        return false
    }

    // MARK: - UDP (the normal DNS path)

    private func handleUDP(_ flow: NEAppProxyUDPFlow) {
        self.trackFlow(+1)

        flow.open(withLocalEndpoint: nil) { [weak self] error in
            guard let self else { return }

            if let error {
                self.nlog("udp open failed: \(error.localizedDescription)")
                self.trackFlow(-1)
                flow.closeReadWithError(nil)
                flow.closeWriteWithError(nil)
                return
            }

            self.readNextDatagrams(flow)
        }
    }

    private func readNextDatagrams(_ flow: NEAppProxyUDPFlow) {
        flow.readDatagrams { [weak self] datagrams, endpoints, error in
            guard let self else { return }

            if let error {
                self.nlog("udp read failed: \(error.localizedDescription)")
                self.finish(flow)
                return
            }

            guard let datagrams, !datagrams.isEmpty,
                  let endpoints, endpoints.count == datagrams.count else {
                self.finish(flow)
                return
            }

            let group = DispatchGroup()

            for (index, datagram) in datagrams.enumerated() {
                let endpoint = endpoints[index]
                let name = DNSQueryName.parse(datagram) ?? "<unparsed>"
                self.nlog("query name=\(name) bytes=\(datagram.count) \(self.classify(name))")

                group.enter()
                self.forward(datagram: datagram) { [weak self] response in
                    defer { group.leave() }
                    guard let self else { return }

                    guard let response else {
                        self.nlog("upstream failed name=\(name)")
                        return
                    }

                    self.recordAddressesIfNeeded(name: name, response: response)

                    flow.writeDatagrams([response], sentBy: [endpoint]) { [weak self] writeError in
                        if let writeError {
                            self?.nlog("udp write failed name=\(name): \(writeError.localizedDescription)")
                        }
                    }
                }
            }

            group.notify(queue: self.queue) { [weak self] in
                self?.readNextDatagrams(flow)
            }
        }
    }

    // MARK: - TCP (DNS over TCP, rare but legal)

    private func handleTCP(_ flow: NEAppProxyTCPFlow) {
        self.trackFlow(+1)

        flow.open(withLocalEndpoint: nil) { [weak self] error in
            guard let self else { return }

            if let error {
                self.nlog("tcp open failed: \(error.localizedDescription)")
                self.trackFlow(-1)
                flow.closeReadWithError(nil)
                flow.closeWriteWithError(nil)
                return
            }

            flow.readData { [weak self] data, readError in
                guard let self else { return }

                if let readError {
                    self.nlog("tcp read failed: \(readError.localizedDescription)")
                    self.finish(flow)
                    return
                }

                guard let data, !data.isEmpty else {
                    self.finish(flow)
                    return
                }

                let name = DNSQueryName.parse(data) ?? "<unparsed>"
                self.nlog("query (tcp) name=\(name) bytes=\(data.count)")

                // Phase 1 keeps this honest: TCP DNS is not forwarded, and the
                // log says so instead of pretending the query succeeded.
                self.nlog("tcp upstream not implemented in phase 1")
                self.finish(flow)
            }
        }
    }

    // MARK: - Upstream transport

    /// Sends one DNS message over UDP to the first upstream that answers.
    private func forward(datagram: Data, completion: @escaping (Data?) -> Void) {
        self.sendUDP(datagram: datagram, upstreamIndex: 0, completion: completion)
    }

    private func sendUDP(datagram: Data, upstreamIndex: Int, completion: @escaping (Data?) -> Void) {
        guard upstreamIndex < upstreams.count else {
            completion(nil)
            return
        }

        let host = NWEndpoint.Host(upstreams[upstreamIndex])
        let port = NWEndpoint.Port(rawValue: 53)!

        let connection = NWConnection(host: host, port: port, using: .udp)
        var finished = false

        let finishOnce: (Data?) -> Void = { [weak self] result in
            guard !finished else { return }
            finished = true
            connection.cancel()
            self?.queue.async { completion(result) }
        }

        connection.stateUpdateHandler = { [weak self] state in
            switch state {
            case .ready:
                connection.send(content: datagram, completion: .contentProcessed { sendError in
                    if let sendError {
                        self?.nlog("upstream send failed: \(sendError.localizedDescription)")
                        finishOnce(nil)
                        return
                    }

                    connection.receiveMessage { content, _, _, receiveError in
                        if let receiveError {
                            self?.nlog("upstream receive failed: \(receiveError.localizedDescription)")
                            finishOnce(nil)
                            return
                        }
                        finishOnce(content)
                    }
                })
            case .failed, .cancelled:
                finishOnce(nil)
            default:
                break
            }
        }

        connection.start(queue: self.queue)

        // A resolver that does not answer in time must not stall the flow.
        self.queue.asyncAfter(deadline: .now() + 5) {
            finishOnce(nil)
        }
    }

    // MARK: - Include-side address collection

    /// In include mode, a name that matches a preset only helps if its resolved
    /// addresses reach the tunnel. The address set the tunnel was started with
    /// is frozen, and the preset's apex domain does not necessarily resolve to
    /// the host the app dials (`cdninstagram.com` has no A records at all, while
    /// `scontent-vie1-1.cdninstagram.com` answers 31.13.84.52), so the addresses
    /// are taken from the live response and handed to the tunnel through a file.
    private func recordAddressesIfNeeded(name: String, response: Data) {
        guard domainsSide == "include", !presetDomains.isEmpty else { return }

        let matched = DomainMatch.firstMatch(name, presetDomains)
        let trustedOrigin = trustedCnameTargets[name.lowercased()]

        // Either the queried name is in a preset, or it is a CNAME target we
        // learned from a name that was.
        guard matched != nil || trustedOrigin != nil else { return }

        if matched != nil {
            for target in DNSAnswerParser.cnameTargets(from: response) {
                trustedCnameTargets[target.lowercased()] = matched
                self.nlog("cname \(name) -> \(target) trusted")
            }
        }

        let addresses = DNSAnswerParser.ipv4Addresses(from: response)
        guard !addresses.isEmpty else { return }

        guard let container = FileManager.default
            .containerURL(forSecurityApplicationGroupIdentifier: "group.org.frkn.dopamine") else {
            return
        }
        let url = container.appendingPathComponent("dnsAllowed.json")

        var known = Set<String>()
        if let data = try? Data(contentsOf: url),
           let stored = try? JSONSerialization.jsonObject(with: data) as? [String] {
            known.formUnion(stored)
        }

        let before = known.count
        known.formUnion(addresses)
        guard known.count != before else { return }

        let list = Array(known).sorted()
        if let json = try? JSONSerialization.data(withJSONObject: list, options: []) {
            try? json.write(to: url, options: .atomic)
            self.nlog("include addresses for \(name): +\(known.count - before) total=\(known.count)")
        }
    }

    // MARK: - Classification

    /// Decides which side a queried name belongs to, by suffix against the
    /// preset domains. Phase 2 only records the decision: the actual route /
    /// address handling is the next phase, so nothing is changed yet.
    private func classify(_ name: String) -> String {
        // The app may have switched presets since this extension started.
        self.refreshPresets()

        guard !presetDomains.isEmpty, !domainsSide.isEmpty else {
            return "-> no-presets"
        }

        guard let matched = DomainMatch.firstMatch(name, presetDomains) else {
            // A CNAME target learned from a matched name is on our side too.
            if let origin = trustedCnameTargets[name.lowercased()] {
                return "-> tunnel via \(origin) (cname)"
            }
            // In include mode an unclassified name must eventually go INTO the
            // tunnel; logging it as unmatched is what makes that leak visible.
            return domainsSide == "include" ? "-> unmatched(leak)" : "-> tunnel"
        }

        return domainsSide == "include"
            ? "-> tunnel via \(matched)"
            : "-> direct via \(matched)"
    }

    // MARK: - Bookkeeping

    private func trackFlow(_ delta: Int) {
        self.flowLock.lock()
        self.activeFlows += delta
        let current = self.activeFlows
        self.flowLock.unlock()
        self.nlog("active flows=\(current)")
    }

    private func finish(_ flow: NEAppProxyFlow) {
        self.trackFlow(-1)
        flow.closeReadWithError(nil)
        flow.closeWriteWithError(nil)
    }

    private func nlog(_ message: String) {
        NSLog("FRKN-DNSPROXY: %@", message)

        // NSLog only reaches the system log, which is not retrievable from a
        // Wi-Fi-paired device. Mirror into the App Group so the log can be
        // pulled with `devicectl device info files` while the tunnel is live.
        guard let container = FileManager.default
            .containerURL(forSecurityApplicationGroupIdentifier: "group.org.frkn.dopamine") else {
            return
        }

        let url = container.appendingPathComponent("dnsproxy.log")
        let line = "\(Date().timeIntervalSince1970) \(message)\n"

        if let handle = try? FileHandle(forWritingTo: url) {
            defer { try? handle.close() }
            // Keep the file small enough to pull on every check.
            if let size = try? handle.seekToEnd(), size > 512 * 1024 {
                try? handle.truncate(atOffset: 0)
            }
            try? handle.seekToEnd()
            try? handle.write(contentsOf: Data(line.utf8))
        } else {
            try? Data(line.utf8).write(to: url)
        }
    }
}

/// Minimal DNS question parser: enough to log the queried name, never used to
/// answer. Returns nil for anything that does not look like a query.
enum DNSQueryName {
    static func parse(_ data: Data) -> String? {
        // Header is 12 bytes; then a sequence of labels terminated by a zero byte.
        guard data.count > 12 else { return nil }

        var offset = 12
        var labels: [String] = []

        while offset < data.count {
            let length = Int(data[data.startIndex + offset])
            if length == 0 { break }

            // Compression pointers cannot appear in the question section.
            if length & 0xC0 != 0 { break }

            let start = offset + 1
            let end = start + length
            guard end <= data.count else { return nil }

            let labelData = data[(data.startIndex + start)..<(data.startIndex + end)]
            guard let label = String(data: labelData, encoding: .utf8) else { return nil }
            labels.append(label)

            offset = end
        }

        return labels.isEmpty ? nil : labels.joined(separator: ".")
    }
}
