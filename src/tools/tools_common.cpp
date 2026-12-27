#include "tools_common.h"

#include <bitset>
#include <chrono>
#include <ctime>
#include <thread>

#include "uci.h"

namespace Stockfish::Tools {

SynchronizedRegionLogger sync_region_cout(std::cout);

std::uint64_t string_hash(const std::string& str) {
    std::uint64_t h = 525201411107845655ull;

    for (auto c : str)
    {
        h ^= static_cast<std::uint64_t>(c);
        h *= 0x5bd1e9955bd1e995ull;
        h ^= h >> 47;
    }

    return h;
}

void PRNG::set_seed_from_time() {
    set_seed(std::uint64_t(std::chrono::system_clock::now().time_since_epoch().count()));
}

void PRNG::set_seed(const std::string& str) {
    if (str.empty())
        set_seed_from_time();
    else if (std::all_of(str.begin(), str.end(), [](unsigned char c) { return std::isdigit(c); }))
        set_seed(std::uint64_t(std::stoull(str)));
    else
        set_seed(string_hash(str));
}

std::uint64_t PRNG::next_random_seed() {
    std::uint64_t seed = 0;
    for (int i = 0; i < 64; ++i)
    {
        const auto off = rand64() % 64;
        seed |= (rand64() & (std::uint64_t(1) << off)) >> off;
        seed <<= 1;
    }
    return seed;
}

std::string now_string() {
    auto now    = std::chrono::system_clock::now();
    auto tp     = std::chrono::system_clock::to_time_t(now);
    auto result = std::string(std::ctime(&tp));

    // remove line endings if they are included at the end
    while (!result.empty() && (result.back() == '\n' || result.back() == '\r'))
        result.pop_back();
    return result;
}

void sleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void set_option(const std::string& name, const std::string& value) {
    if (Options.count(name))
        Options[name] = value;
    else
        sync_cout << "No such option: " << name << sync_endl;
}

int piece_index(const Variant* v, PieceType pt) {
    const int squares = (v->maxFile + 1) * (v->maxRank + 1);
    return v->nnueLayouts[NNUE_LAYOUT_KING].pieceSquareIndex[WHITE][make_piece(WHITE, pt)]
         / (2 * squares);
}

PieceType nnue_king(const Variant* v) { return v->nnueLayouts[NNUE_LAYOUT_KING].king; }

int nnue_king_squares(const Variant* v) {
    // The inverse of the calculation of the dimensions in Variant::conclude()
    const int squares    = (v->maxFile + 1) * (v->maxRank + 1);
    const int pockets    = v->nnueUsePockets ? 2 * (v->maxFile + 1) : 0;
    const int pieceTypes = int(std::bitset<64>(v->pieceTypes).count());
    const int king       = nnue_king(v) != NO_PIECE_TYPE;
    return v->nnueLayouts[NNUE_LAYOUT_KING].dimensions
         / ((2 * pieceTypes - king) * squares + 2 * (pieceTypes - king) * pockets);
}

}  // namespace Stockfish::Tools
