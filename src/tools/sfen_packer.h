#ifndef _SFEN_PACKER_H_
#define _SFEN_PACKER_H_

#include "types.h"

#include "packed_sfen.h"

#include <cstdint>

namespace Stockfish {
    class Position;
    struct StateInfo;
    namespace Search { class Worker; }
}

namespace Stockfish::Tools {

    int set_from_packed_sfen(Position& pos, const PackedSfen& sfen, StateInfo* si, Search::Worker* th);
    PackedSfen sfen_pack(const Position& pos);
}

#endif