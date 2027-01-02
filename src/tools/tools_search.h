#ifndef TOOLS_SEARCH_H_INCLUDED
#define TOOLS_SEARCH_H_INCLUDED

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "position.h"
#include "search.h"
#include "thread.h"
#include "types.h"

namespace Stockfish::Tools {

// A pair of score and principal variation
using ValueAndPV = std::pair<Value, std::vector<Move>>;

// Gives the tools access to a search worker, so that they can search arbitrary
// positions synchronously on its thread. It is the only friend of Search::Worker
// among the tools, i.e., everything the tools need from the search is here.
class SearchThread {
   public:
    explicit SearchThread(Search::Worker& w) :
        workerRef(w) {}

    Search::Worker&    worker() { return workerRef; }
    std::size_t        id() const { return workerRef.threadIdx; }
    Position&          root_pos() { return workerRef.rootPos; }
    Search::RootMoves& root_moves() { return workerRef.rootMoves; }

    // The callback is called with every position that is statically evaluated
    // by this thread, which has to be the current one
    void set_eval_callback(std::function<void(const Position&)> f);
    void clear_eval_callback();

    // Has to be called before the first search of a command, since the state of the
    // worker is either not initialized yet or left over from a "go" command
    void prepare();

    // Prepares the worker and the search stack for a search of the position.
    // The root is at stack + 7. Returns false if there are no legal moves.
    static constexpr int StackOffset = 7;
    static constexpr int StackSize   = MAX_PLY + 10;
    bool                 init(Position& pos, Search::Stack* stack);

    Value      evaluate(Position& pos);
    ValueAndPV qsearch(Position& pos);
    ValueAndPV search(Position& pos, Depth depth, std::size_t multiPV, std::uint64_t nodesLimit);

    // Building blocks for the MCTS
    Value search_pv(
      Position& pos, Search::Stack* ss, Value alpha, Value beta, Depth depth, Depth rootDepth);
    void do_move(Position& pos, Move move, StateInfo& st, Search::Stack* ss) {
        workerRef.do_move(pos, move, st, ss);
    }
    void undo_move(Position& pos, Move move) { workerRef.undo_move(pos, move); }

   private:
    Search::Worker& workerRef;
};

// The main search thread, for tools that only need a thread to set up positions
inline SearchThread main_search_thread() { return SearchThread(*Threads.main_thread()->worker); }

// Runs a copy of the function on every search thread and waits for them to finish
template<typename FuncT>
void execute_with_workers(const FuncT& func) {
    Threads.stop = Threads.abort   = false;
    Threads.main_manager()->ponder = false;

    for (auto&& thread : Threads)
        thread->run_custom_job([func, worker = thread->worker.get()]() mutable {
            SearchThread th(*worker);
            th.prepare();
            func(th);
        });

    for (auto&& thread : Threads)
        thread->wait_for_search_finished();
}

// The root moves of the last search on the thread of the position
inline Search::RootMoves& root_moves(const Position& pos) {
    return SearchThread(*pos.this_thread()).root_moves();
}

// The following functions search on the thread the position was set up with,
// and have to be called from that thread

// Static evaluation of the position
Value evaluate(Position& pos);

// Quiescence search, which does not use the transposition table
ValueAndPV qsearch(Position& pos);

// Search with a fixed depth, or a static evaluation (depth < 0)
// or quiescence search (depth == 0). The node limit is only checked
// between iterations. With multiPV > 1 see root_moves() for all lines.
ValueAndPV search(Position& pos, int depth, std::size_t multiPV = 1, std::uint64_t nodesLimit = 0);

namespace MCTS {

struct MctsContinuation {
    std::uint64_t     numVisits;
    Value             value;
    float             actionValue;
    std::vector<Move> pv;
};

ValueAndPV
search_mcts(Position& pos, std::uint64_t nodes, Depth leafDepth, float explorationFactor);

std::vector<MctsContinuation> search_mcts_multipv(Position&     pos,
                                                  std::uint64_t numPlayouts,
                                                  Depth         leafDepth,
                                                  float         explorationFactor);
}

// The engine adds a bonus for the remaining checks to the output of the network,
// so the training target must not contain it. Scores of decided games have no such bonus.
inline Value without_check_bonus(const Position& pos, Value v) {
    if (!pos.check_counting() || is_decisive(v))
        return v;

    Color us = pos.side_to_move();
    return v - 6 * NnueEvalScale / (5 * pos.checks_remaining(us))
             + 6 * NnueEvalScale / (5 * pos.checks_remaining(~us));
}

}  // namespace Stockfish::Tools

#endif
