#ifndef CIDR_COLLAPSE_H
#define CIDR_COLLAPSE_H

#include <QStringList>
#include <QVector>
#include <QtGlobal>

#include <algorithm>

// Turns a list of individual IPv4 addresses into the smallest set of CIDR blocks
// that still covers every one of them.
//
// Why this exists: one domain commonly answers with a whole /23 of addresses
// (youtube.com -> 142.251.150.4 .. 142.251.157.4). Feeding each address to the
// network extension as its own route bloats the tunnel config, while taking only
// the first address (what the code used to do) leaves the rest of the range on
// the wrong side of the tunnel and the site works intermittently.
namespace CidrCollapse
{
    struct Block
    {
        quint32 network = 0;
        int prefix = 32;
    };

    inline QString blockToString(const Block &block)
    {
        const quint32 mask = block.prefix == 0 ? 0 : (0xFFFFFFFFu << (32 - block.prefix));
        const quint32 net = block.network & mask;
        return QStringLiteral("%1.%2.%3.%4/%5")
                .arg((net >> 24) & 0xFF)
                .arg((net >> 16) & 0xFF)
                .arg((net >> 8) & 0xFF)
                .arg(net & 0xFF)
                .arg(block.prefix);
    }

    inline bool addressInBlock(quint32 address, const Block &block)
    {
        if (block.prefix <= 0) {
            return true;
        }
        if (block.prefix >= 32) {
            return address == block.network;
        }
        const quint32 mask = 0xFFFFFFFFu << (32 - block.prefix);
        return (address & mask) == (block.network & mask);
    }

    // Emits aligned CIDR blocks covering [first, last] inclusive.
    inline void emitRange(quint32 first, quint32 last, QVector<Block> &out)
    {
        while (first <= last) {
            // The largest block that starts at `first` and still fits the range.
            int prefix = 32;
            while (prefix > 0) {
                const int candidate = prefix - 1;
                const quint32 size = 1u << (32 - candidate);
                const quint32 mask = 0xFFFFFFFFu << (32 - candidate);
                if ((first & mask) != first) {
                    break; // not aligned, cannot grow
                }
                if (static_cast<quint64>(first) + size - 1 > last) {
                    break; // would overshoot the range
                }
                prefix = candidate;
            }
            const quint32 size = 1u << (32 - prefix);
            out.append(Block{ first, prefix });
            if (size == 0) {
                break; // /0 guard, cannot happen for prefix >= 0 with size 1<<32
            }
            const quint64 next = static_cast<quint64>(first) + size;
            if (next > 0xFFFFFFFFull) {
                break;
            }
            first = static_cast<quint32>(next);
        }
    }

    // `existing` blocks are subtracted: an address already covered by one of them
    // is dropped instead of producing a redundant more-specific route.
    inline QVector<Block> collapse(const QVector<quint32> &addresses,
                                   const QVector<Block> &existing = {})
    {
        QVector<quint32> sorted;
        sorted.reserve(addresses.size());
        for (quint32 address : addresses) {
            bool skip = false;
            for (const Block &block : existing) {
                if (addressInBlock(address, block)) {
                    skip = true;
                    break;
                }
            }
            if (!skip) {
                sorted.append(address);
            }
        }
        if (sorted.isEmpty()) {
            return {};
        }

        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

        QVector<Block> result;
        quint32 rangeStart = sorted.first();
        quint32 rangeEnd = sorted.first();
        for (int i = 1; i < sorted.size(); ++i) {
            const quint32 address = sorted.at(i);
            if (rangeEnd != 0xFFFFFFFFu && address == rangeEnd + 1) {
                rangeEnd = address;
                continue;
            }
            emitRange(rangeStart, rangeEnd, result);
            rangeStart = address;
            rangeEnd = address;
        }
        emitRange(rangeStart, rangeEnd, result);
        return result;
    }

    inline QStringList collapseToStrings(const QVector<quint32> &addresses,
                                         const QVector<Block> &existing = {})
    {
        QStringList out;
        for (const Block &block : collapse(addresses, existing)) {
            out.append(blockToString(block));
        }
        return out;
    }
}

#endif // CIDR_COLLAPSE_H
