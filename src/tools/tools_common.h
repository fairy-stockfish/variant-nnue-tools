#ifndef TOOLS_COMMON_H_INCLUDED
#define TOOLS_COMMON_H_INCLUDED

// Helpers that are only used by the tools. They are kept out of the engine
// files, so that the latter can be synchronized with Fairy-Stockfish easily.

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <deque>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "bitboard.h"
#include "misc.h"
#include "types.h"
#include "variant.h"

namespace Stockfish::Tools {

constexpr Color Colors[2] = {WHITE, BLACK};

// This logger allows printing many parts in a region atomically
// but doesn't block the threads trying to append to other regions.
// Instead if some region tries to pring while other region holds
// the lock the messages are queued to be printed as soon as the
// current region releases the lock.
struct SynchronizedRegionLogger {
    using RegionId = std::uint64_t;

    struct Region {
        friend struct SynchronizedRegionLogger;

        Region() :
            logger(nullptr),
            region_id(0),
            is_held(false) {}

        Region(const Region&)            = delete;
        Region& operator=(const Region&) = delete;

        Region(Region&& other) :
            logger(other.logger),
            region_id(other.region_id),
            is_held(other.is_held) {
            other.logger  = nullptr;
            other.is_held = false;
        }

        Region& operator=(Region&& other) {
            if (is_held && logger != nullptr)
            {
                logger->release_region(region_id);
            }

            logger    = other.logger;
            region_id = other.region_id;
            is_held   = other.is_held;

            other.is_held = false;

            return *this;
        }

        ~Region() { unlock(); }

        void unlock() {
            if (is_held)
            {
                is_held = false;

                if (logger != nullptr)
                    logger->release_region(region_id);
            }
        }

        Region& operator<<(std::ostream& (*pManip)(std::ostream&) ) {
            if (logger != nullptr)
                logger->write(region_id, pManip);

            return *this;
        }

        template<typename T>
        Region& operator<<(const T& value) {
            if (logger != nullptr)
                logger->write(region_id, value);

            return *this;
        }

       private:
        SynchronizedRegionLogger* logger;
        RegionId                  region_id;
        bool                      is_held;

        Region(SynchronizedRegionLogger& log, RegionId id) :
            logger(&log),
            region_id(id),
            is_held(true) {}
    };

   private:
    struct RegionBookkeeping {
        RegionBookkeeping(RegionId rid) :
            id(rid),
            is_held(true) {}

        std::vector<std::string> pending_parts;
        RegionId                 id;
        bool                     is_held;
    };

    RegionId init_next_region() {
        static RegionId next_id = 0;

        std::lock_guard lock(mutex);

        const auto id = next_id++;
        regions.emplace_back(id);

        return id;
    }

    void write(RegionId id, std::ostream& (*pManip)(std::ostream&) ) {
        std::lock_guard lock(mutex);

        if (regions.empty())
            return;

        if (id == regions.front().id)
        {
            // We can just directly print to the output because
            // we are at the front of the region queue.
            out << *pManip;
        }
        else
        {
            // We have to schedule the print until previous regions are
            // processed
            auto* region = find_region_nolock(id);
            if (region == nullptr)
                return;

            std::stringstream ss;
            ss << *pManip;
            region->pending_parts.emplace_back(std::move(ss).str());
        }
    }

    template<typename T>
    void write(RegionId id, const T& value) {
        std::lock_guard lock(mutex);

        if (regions.empty())
            return;

        if (id == regions.front().id)
        {
            // We can just directly print to the output because
            // we are at the front of the region queue.
            out << value;
        }
        else
        {
            // We have to schedule the print until previous regions are
            // processed
            auto* region = find_region_nolock(id);
            if (region == nullptr)
                return;

            std::stringstream ss;
            ss << value;
            region->pending_parts.emplace_back(std::move(ss).str());
        }
    }

    std::ostream& out;

    std::deque<RegionBookkeeping> regions;

    std::mutex mutex;

    RegionBookkeeping* find_region_nolock(RegionId id) {
        // Linear search because the amount of concurrent regions should be small.
        auto it = std::find_if(regions.begin(), regions.end(),
                               [id](const RegionBookkeeping& r) { return r.id == id; });

        if (it == regions.end())
            return nullptr;
        else
            return &*it;
    }

    void release_region(RegionId id) {
        std::lock_guard lock(mutex);

        auto* region = find_region_nolock(id);
        if (region == nullptr)
            return;

        region->is_held = false;

        process_backlog_nolock();
    }

    void process_backlog_nolock() {
        while (!regions.empty())
        {
            auto& region = regions.front();

            for (auto& part : region.pending_parts)
            {
                out << part;
            }

            // If the region is still held then we don't
            // want to start printing stuff from the next region.
            if (region.is_held)
                break;

            regions.pop_front();
        }
    }

   public:
    SynchronizedRegionLogger(std::ostream& s) :
        out(s) {}

    [[nodiscard]] Region new_region() {
        const auto id = init_next_region();
        return Region(*this, id);
    }
};

extern SynchronizedRegionLogger sync_region_cout;

std::uint64_t string_hash(const std::string& str);

// The xorshift64star generator of the engine (see misc.h) with
// additional ways to set the seed and to draw numbers
class PRNG {

    std::uint64_t s;

    std::uint64_t rand64() {

        s ^= s >> 12, s ^= s << 25, s ^= s >> 27;
        return s * 2685821657736338717LL;
    }

   public:
    PRNG() { set_seed_from_time(); }
    PRNG(std::uint64_t seed) :
        s(seed) {
        assert(seed);
    }
    PRNG(const std::string& seed) { set_seed(seed); }

    template<typename T>
    T rand() {
        return T(rand64());
    }

    // Returns a random number from 0 to n-1. (Not uniform distribution, but this is enough in reality)
    std::uint64_t rand(std::uint64_t n) { return rand<std::uint64_t>() % n; }

    // Return the random seed used internally.
    std::uint64_t get_seed() const { return s; }

    void set_seed(std::uint64_t seed) { s = seed; }
    void set_seed_from_time();
    void set_seed(const std::string& str);

    std::uint64_t next_random_seed();
};

// Display a random seed. (For debugging)
inline std::ostream& operator<<(std::ostream& os, PRNG& prng) {
    os << "PRNG::seed = " << std::hex << prng.get_seed() << std::dec;
    return os;
}

// Returns a string that represents the current time
std::string now_string();
void        sleep(int ms);

namespace Algo {
// Fisher-Yates
template<typename Rng, typename T>
void shuffle(std::vector<T>& buf, Rng&& prng) {
    const auto size = buf.size();
    for (uint64_t i = 0; i < size; ++i)
        std::swap(buf[i], buf[prng.rand(size - i) + i]);
}
}

// Something like Path class in C#. File name manipulation.
// Match with the C# method name.
struct Path {
    // Combine the path name and file name and return it.
    // If the folder name is not an empty string, append it if there is no'/' or'\\' at the end.
    static std::string combine(const std::string& folder, const std::string& filename) {
        if (folder.length() >= 1 && *folder.rbegin() != '/' && *folder.rbegin() != '\\')
            return folder + "/" + filename;

        return folder + filename;
    }

    // Get the file name part (excluding the folder name) from the full path expression.
    static std::string get_file_name(const std::string& path) {
        // I don't know which "\" or "/" is used.
        auto path_index1 = path.find_last_of("\\") + 1;
        auto path_index2 = path.find_last_of("/") + 1;
        auto path_index  = std::max(path_index1, path_index2);

        return path.substr(path_index);
    }
};

// Sets an UCI option like the setoption command
void set_option(const std::string& name, const std::string& value);

// The number of a piece type in the training data and for the trainer. The royal
// piece the NNUE features are relative to comes last, see Variant::conclude().
int piece_index(const Variant* v, PieceType pt);

// The royal piece the NNUE features are relative to, if any
PieceType nnue_king(const Variant* v);

// The number of squares the royal piece can be on
int nnue_king_squares(const Variant* v);

}  // namespace Stockfish::Tools

#endif
