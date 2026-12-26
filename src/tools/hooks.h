#ifndef TOOLS_HOOKS_H_INCLUDED
#define TOOLS_HOOKS_H_INCLUDED

// The interface between the engine and the tools. This is the only header of
// the tools that is included by engine files. In order to keep merges with
// Fairy-Stockfish simple, all changes in the engine files are marked with a
// comment starting with "Tools:" and limited to calls and conditions using
// the declarations below. To list them, search for "Tools:" in src/.

#include <functional>
#include <iosfwd>
#include <string>

namespace Stockfish {

class Position;

namespace UCI {
struct OptionsMap;
}

namespace Tools {

// Friend of Search::Worker, see tools_search.h
class SearchThread;

// Scale of the NNUE evaluation (in 1/1024). In contrast to the engine the tools do
// not scale it with the material, to avoid divergence in reinforcement learning.
constexpr int NnueEvalScale = 1200;

// UCI options "PruneAtShallowDepth" and "EnableTranspositionTable"
extern bool pruneAtShallowDepth;
extern bool enableTranspositionTable;

// Disables the transposition table in the current thread
inline thread_local bool ttDisabledInThread = false;

// Is called with each position that is evaluated by the search of the current thread
inline thread_local const std::function<void(const Position&)>* evalCallback = nullptr;

// Adds the UCI options of the tools
void init_options(UCI::OptionsMap& o);

// Runs the command if it belongs to the tools, returns false otherwise
bool process_command(const std::string& token, std::istringstream& is, Position& pos);

}  // namespace Tools

}  // namespace Stockfish

#endif
