#ifndef _SEARCH_QUALITY_H_
#define _SEARCH_QUALITY_H_

#include <sstream>

namespace Stockfish::Tools {

    // Runs the training data generator search (Search::search with a soft node limit)
    // on a list of FENs and writes value, best move, nodes, depth and time per position.
    // Used to measure label quality vs. search configuration.
    void search_quality(std::istringstream& is);

}

#endif
