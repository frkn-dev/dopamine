#ifndef SPLIT_PRESET_POLICY_H
#define SPLIT_PRESET_POLICY_H

#include <QString>

// Which side of the tunnel a checked service preset lands on.
//
// The user has two intents, and both must work on iOS (per-app splitting is not
// available there, so the only lever is the set of names/ranges routed each way):
//
//   "Only these go through the VPN"   -> direction OnlySelected,  presets -> include
//   "These are the only ones that go  -> direction AllExcept,     presets -> exclude
//    around the VPN"
//
// A checked preset is the user's *selection*; the direction decides the side.
// That is what the screen already promises ("routed opposite to the default"),
// and it is what this policy implements.
//
// Two presets are not symmetrical and keep their intrinsic side:
//   * "Blocked in RU" exists precisely because those hosts do not work from a
//     Russian address, so it must never be pushed to the direct side — in
//     AllExcept it is simply left inside the tunnel.
namespace SplitPresetPolicy
{
    enum Direction
    {
        AllSites = 0,
        OnlySelected = 1,
        AllExceptSelected = 2
    };

    enum class Side
    {
        None,     // the preset contributes nothing in this direction
        Include,  // routed through the tunnel
        Exclude   // routed around the tunnel
    };

    inline bool isAlwaysVpnPreset(const QString &presetId)
    {
        return presetId == QLatin1String("builtin-ru-vpn");
    }

    // Everything else follows the direction, including "RU services" and
    // "Online Banking": the owner asked for "VPN only for these services" to be
    // expressible, and pinning RU services to the direct side made that
    // impossible — checking it in OnlySelected produced an empty include set and
    // the app silently fell back to a full tunnel.
    inline Side sideFor(const QString &presetId, int direction)
    {
        if (direction == OnlySelected) {
            return Side::Include;
        }
        if (direction == AllExceptSelected) {
            // Blocked-in-RU hosts must stay inside the tunnel; everything the
            // user checked is what they want to keep out of it.
            return isAlwaysVpnPreset(presetId) ? Side::None : Side::Exclude;
        }
        // AllSites: nothing is split, the presets are inert.
        return Side::None;
    }

    // A direction is usable only when it can actually produce routes. With
    // "only selected" and an empty selection the tunnel would carry no traffic
    // at all, so the caller must fall back to AllSites instead of connecting to
    // a black hole.
    inline bool hasUsableSelection(int direction, bool hasManualSites, int enabledPresetCount)
    {
        if (direction == OnlySelected) {
            return hasManualSites || enabledPresetCount > 0;
        }
        return hasManualSites || enabledPresetCount > 0;
    }
}

#endif // SPLIT_PRESET_POLICY_H
