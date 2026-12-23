import Foundation
import Network
import NetworkExtension

/// Live updates of the include address set.
///
/// The tunnel starts with a frozen `allowedIPs` list, but the hosts an app
/// actually dials are rarely the preset's apex domains: measured live,
/// `cdninstagram.com` has no A records at all while
/// `scontent-vie1-1.cdninstagram.com` answers 31.13.84.52. Without adding those
/// addresses after the fact, "only these services go through the VPN" leaks the
/// media CDN outside the tunnel — which is exactly the reported symptom (the
/// feed loads, Reels do not).
///
/// The DNS proxy writes resolved addresses into the App Group; this polls that
/// file and re-applies the network settings when it changes.
extension PacketTunnelProvider {
    func startDynamicRouteUpdates(tunnelConfiguration: TunnelConfiguration) {
        self.routingConfiguration = tunnelConfiguration
        self.dynamicRouteTimer?.invalidate()

        let timer = Timer(timeInterval: 2.0, repeats: true) { [weak self] _ in
            self?.applyDynamicRoutesIfNeeded()
        }

        RunLoop.main.add(timer, forMode: .common)
        self.dynamicRouteTimer = timer
        wg_log(.info, message: "Dynamic route updates started")
    }

    func stopDynamicRouteUpdates() {
        self.dynamicRouteTimer?.invalidate()
        self.dynamicRouteTimer = nil
        self.routingConfiguration = nil
        self.lastDynamicRouteKey = nil
    }

    private func applyDynamicRoutesIfNeeded() {
        guard var configuration = self.routingConfiguration else { return }

        guard let container = FileManager.default
            .containerURL(forSecurityApplicationGroupIdentifier: "group.org.frkn.dopamine") else {
            return
        }

        let url = container.appendingPathComponent("dnsAllowed.json")
        guard let data = try? Data(contentsOf: url),
              let stored = try? JSONSerialization.jsonObject(with: data) as? [String],
              !stored.isEmpty else {
            return
        }

        let key = stored.sorted().joined(separator: ",")
        guard key != self.lastDynamicRouteKey else { return }

        var ranges: [IPAddressRange] = []
        for address in stored {
            if let range = IPAddressRange(from: address + "/32") {
                ranges.append(range)
            }
        }
        guard !ranges.isEmpty else { return }

        var added = 0
        for peerIndex in configuration.peers.indices {
            let existing = Set(configuration.peers[peerIndex].allowedIPs.map { $0.stringRepresentation })
            for range in ranges where !existing.contains(range.stringRepresentation) {
                configuration.peers[peerIndex].allowedIPs.append(range)
                added += 1
            }
        }

        guard added > 0 else {
            self.lastDynamicRouteKey = key
            return
        }

        let generator = PacketTunnelSettingsGenerator(
            tunnelConfiguration: configuration,
            resolvedEndpoints: configuration.peers.map { $0.endpoint }
        )
        let settings = generator.generateNetworkSettings()

        self.setTunnelNetworkSettings(settings) { error in
            if let error {
                wg_log(.error, message: "Dynamic routes failed: \(error.localizedDescription)")
            } else {
                wg_log(.info, message: "Dynamic routes applied: +\(added) addresses, total \(stored.count)")
            }
        }

        // Keep the extended configuration so the next update builds on it.
        self.routingConfiguration = configuration
        self.lastDynamicRouteKey = key
    }
}
