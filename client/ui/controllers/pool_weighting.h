#pragma once

#include <algorithm>

// Weighting of the addresses of one pool — the part of the address choice that
// decides how evenly a pool is used. Kept free of Qt and of the controllers so
// the arithmetic can be exercised on its own (see the numbers in the header
// comment of each function); the draw itself is a plain weighted random pick.
//
// Why this exists at all: a pool of equal nodes that is picked "best ping first"
// collapses onto one machine — one eu node carried 100 live peers while its
// neighbour carried 20, at identical declared weights. Two dampers fix it:
//
//   load  — absolute utilisation of the node (0..1) from /v1/nodes/load. It
//           reads near zero on a fleet that is far from its limit, so it only
//           acts as a safety valve when a node really starts to fill up.
//   share — this node's slice of the pool's live peers. That is the signal that
//           actually evens a pool out: the node holding most of the peers is
//           drawn less often and the skew drains as clients reconnect.
//
// Both are neutral when their data is missing: an unknown load or an unknown
// peer count must never look like "free" or like "empty".
namespace PoolWeighting
{
// A node that reports full load still gets a share of the draw — dropping it
// entirely would empty the pool if every node looked busy.
constexpr double kMinLoadFactor = 0.15;
// Same idea for the occupancy factor: bounded so one bad reading cannot zero a
// node out, and capped so an idle node cannot take the whole pool.
constexpr double kMinShareFactor = 0.1;
constexpr double kMaxShareFactor = 2.0;

// `peersKnown` counts the nodes of the pool that reported a peer count (at
// least 2, otherwise there is nothing to compare against and the factor is 1).
//
// An even split is neutral: with N nodes each holding 1/N the factor is exactly
// 1.0. Below the average the factor rises above 1 (an idle node takes more new
// connections), above it falls below 1. Normalising by the even-split value is
// what lets an idle node overtake an average one — a bare (1 - share) never
// would, and the pool would stay lopsided forever.
inline double shareFactor(double peers, double peersSum, int peersKnown)
{
    if (peersKnown < 2 || peersSum <= 0.0 || peers < 0.0) {
        return 1.0;
    }
    const double share = peers / peersSum;
    const double evenSplit = 1.0 / static_cast<double>(peersKnown);
    const double normalised = (1.0 - share) / (1.0 - evenSplit);
    return std::clamp(normalised, kMinShareFactor, kMaxShareFactor);
}

// Declared weight of the address, damped by utilisation and by the node's own
// slice of the pool. `load < 0` and `peers < 0` mean "no data" and leave their
// factor at 1.0. The result is never below 1, so every address keeps a
// non-zero chance of being drawn.
inline double effectiveWeight(double weight, double load, double peers, double peersSum, int peersKnown)
{
    const double base = weight > 0.0 ? weight : 100.0;
    double factor = 1.0;
    if (load >= 0.0) {
        factor *= std::max(1.0 - load, kMinLoadFactor);
    }
    factor *= shareFactor(peers, peersSum, peersKnown);
    return std::max(1.0, base * factor);
}
} // namespace PoolWeighting
