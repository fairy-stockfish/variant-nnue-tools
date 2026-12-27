#include "tools_search.h"

#include <algorithm>
#include <cassert>
#include <cstdlib>

#include "misc.h"
#include "movegen.h"
#include "syzygy/tbprobe.h"
#include "uci.h"

namespace Stockfish::Tools {

using Search::PVMoves;
using Search::RootMove;
using Search::Stack;

bool pruneAtShallowDepth      = true;
bool enableTranspositionTable = true;

namespace {
thread_local std::function<void(const Position&)> evalCallbackStorage;
}

void SearchThread::set_eval_callback(std::function<void(const Position&)> f) {
    evalCallbackStorage = std::move(f);
    evalCallback        = &evalCallbackStorage;
}

void SearchThread::clear_eval_callback() {
    evalCallback        = nullptr;
    evalCallbackStorage = nullptr;
}

void SearchThread::prepare() {
    Search::LimitsType limits;
    limits.startTime = now();
    workerRef.limits = limits;

    // Without limits this only sets the start time, which is read by check_time()
    if (workerRef.is_mainthread())
    {
        auto* manager = workerRef.main_manager();
        manager->tm.init(workerRef.rootPos, workerRef.limits, WHITE, 0, workerRef.options,
                         manager->originalTimeAdjust);
    }

    // The other histories are initialized by Worker::clear()
    workerRef.lowPlyHistory.fill(102);
}

bool SearchThread::init(Position& pos, Stack* stack) {

    assert(pos.this_thread() == &workerRef);

    std::fill(stack, stack + StackSize, Stack{});
    Stack* ss = stack + StackOffset;

    // Includes the root itself, since the MCTS starts one ply later
    for (int i = StackOffset; i >= 0; --i)
    {
        (ss - i)->continuationHistory =
          &workerRef.continuationHistory[0][0][NO_PIECE][0];  // Use as a sentinel
        (ss - i)->continuationCorrectionHistory =
          &workerRef.continuationCorrectionHistory[NO_PIECE][0];
        (ss - i)->staticEval = VALUE_NONE;
    }

    for (int i = 0; i <= MAX_PLY + 2; ++i)
        (ss + i)->ply = i;

    // The position is set up and moves are made outside of the search
    workerRef.accumulatorStack.reset();

    workerRef.nodes = workerRef.tbHits = workerRef.bestMoveChanges = 0;

    workerRef.nmpMinPly = workerRef.selDepth = 0;
    workerRef.pvIdx = workerRef.pvLast = 0;
    workerRef.rootDepth                = 0;
    workerRef.rootDelta                = 2 * VALUE_INFINITE;
    workerRef.lastBestValue            = -VALUE_INFINITE;
    workerRef.optimism[WHITE] = workerRef.optimism[BLACK] = VALUE_ZERO;
    workerRef.lastIterationIdxPV.clear();

    // The histories are intentionally not cleared, since that takes
    // a lot of time compared to searches with a low depth

    auto& rootMoves = workerRef.rootMoves;
    rootMoves.clear();
    for (const auto& m : MoveList<LEGAL>(pos))
        rootMoves.emplace_back(m);

    // Check if we're at a terminal node. Otherwise we end up returning
    // malformed PV later on.
    if (rootMoves.empty())
        return false;

    workerRef.tbConfig = Tablebases::rank_root_moves(workerRef.options, pos, rootMoves);

    return true;
}

Value SearchThread::evaluate(Position& pos) {
    workerRef.accumulatorStack.reset();
    workerRef.lastBestValue   = -VALUE_INFINITE;
    workerRef.optimism[WHITE] = workerRef.optimism[BLACK] = VALUE_ZERO;
    return workerRef.evaluate(pos);
}

ValueAndPV SearchThread::qsearch(Position& pos) {
    Stack   stack[StackSize];
    PVMoves pv;

    if (!init(pos, stack))
        return {};

    Stack* ss = stack + StackOffset;
    ss->pv    = &pv;

    if (pos.is_optional_game_end())
        return {VALUE_DRAW, {}};

    // Do not use the TT in qsearch. Otherwise the stand pat value can be replaced
    // by TT values of previous deeper searches (e.g., of the parent position),
    // so the result would not be a pure quiescence search value.
    struct TTDisabler {
        TTDisabler() { ttDisabledInThread = true; }
        ~TTDisabler() { ttDisabledInThread = false; }
    } ttDisabler;

    const Value bestValue = workerRef.qsearch<PV>(pos, ss, -VALUE_INFINITE, VALUE_INFINITE);

    return {bestValue, std::vector<Move>(pv.begin(), pv.end())};
}

// A simplified version of Search::Worker::iterative_deepening()
// for a fixed depth and without time management and output
ValueAndPV
SearchThread::search(Position& pos, Depth depth, std::size_t multiPV, std::uint64_t nodesLimit) {
    Stack   stack[StackSize];
    PVMoves pv;

    if (!init(pos, stack))
        return {};

    Stack* ss = stack + StackOffset;
    ss->pv    = &pv;

    auto&       rootMoves = workerRef.rootMoves;
    auto&       rootDepth = workerRef.rootDepth;
    auto&       pvIdx     = workerRef.pvIdx;
    auto&       pvLast    = workerRef.pvLast;
    const Color us        = pos.side_to_move();

    // Do not exceed the number of moves in this situation
    multiPV = std::min(multiPV, rootMoves.size());

    // The node limit is per line
    nodesLimit *= multiPV;

    depth = std::min(depth, MAX_PLY - 1);

    while (rootDepth < depth && !(nodesLimit && workerRef.nodes >= nodesLimit))
    {
        ++rootDepth;

        for (std::size_t i = 0; i < rootMoves.size(); ++i)
        {
            rootMoves[i].previousScore      = rootMoves[i].score;
            rootMoves[i].previousPV         = rootMoves[i].pv;
            rootMoves[i].previousScoreExact = i < multiPV;
        }

        std::size_t pvFirst = pvLast = 0;

        // MultiPV loop. We perform a full root search for each PV line
        for (pvIdx = 0; pvIdx < multiPV; ++pvIdx)
        {
            if (pvIdx == pvLast)
            {
                pvFirst = pvLast;
                for (pvLast++; pvLast < rootMoves.size(); pvLast++)
                    if (rootMoves[pvLast].tbRank != rootMoves[pvFirst].tbRank)
                        break;
            }

            workerRef.lastIterationIdxPV = rootMoves[pvIdx].previousPV;
            workerRef.selDepth           = 0;

            // Aspiration window as in the engine, but independent of the thread
            int         delta = 5 + std::abs(rootMoves[pvIdx].meanSquaredScore) / 10193;
            const Value avg   = rootMoves[pvIdx].averageScore;
            delta *= 1 + pos.captures_to_hand();
            Value alpha = std::max(avg - delta, -VALUE_INFINITE);
            Value beta  = std::min(avg + delta, VALUE_INFINITE);

            workerRef.optimism[us]  = 114 * avg / (std::abs(avg) + 85);
            workerRef.optimism[~us] = -workerRef.optimism[us];

            while (true)
            {
                workerRef.rootDelta = beta - alpha;
                const Value bestValue =
                  workerRef.search<Root>(pos, ss, alpha, beta, rootDepth, false);
                workerRef.lastBestValue = bestValue;

                std::stable_sort(rootMoves.begin() + pvIdx, rootMoves.begin() + pvLast);

                if (bestValue <= alpha)
                {
                    beta  = alpha;
                    alpha = std::max(bestValue - delta, -VALUE_INFINITE);
                }
                else if (bestValue >= beta)
                {
                    alpha = std::max(beta - delta, alpha);
                    beta  = std::min(bestValue + delta, VALUE_INFINITE);
                }
                else
                    break;

                delta += 47 * delta / 128;

                assert(alpha >= -VALUE_INFINITE && beta <= VALUE_INFINITE);
            }

            // Sort the PV lines searched so far
            std::stable_sort(rootMoves.begin() + pvFirst, rootMoves.begin() + pvIdx + 1);
        }
    }

    // The scores of the following static evaluations do not depend on the last line
    pvIdx = 0;

    // Considering multiPV, the score of rootMoves[0] is returned as best value.
    std::vector<Move> moves;
    for (Move move : rootMoves[0].pv)
    {
        if (!move.is_ok())
            break;
        moves.push_back(move);
    }

    return {rootMoves[0].score, moves};
}

Value SearchThread::search_pv(
  Position& pos, Stack* ss, Value alpha, Value beta, Depth depth, Depth rootDepth) {
    workerRef.rootDepth = rootDepth;
    workerRef.rootDelta = beta - alpha;
    return workerRef.search<PV>(pos, ss, alpha, beta, depth, false);
}


Value evaluate(Position& pos) { return SearchThread(*pos.this_thread()).evaluate(pos); }

ValueAndPV qsearch(Position& pos) { return SearchThread(*pos.this_thread()).qsearch(pos); }

ValueAndPV search(Position& pos, int depth, std::size_t multiPV, std::uint64_t nodesLimit) {

    SearchThread thread(*pos.this_thread());

    return depth < 0  ? ValueAndPV{thread.evaluate(pos), {}}
         : depth == 0 ? thread.qsearch(pos)
                      : thread.search(pos, depth, multiPV, nodesLimit);
}

}  // namespace Stockfish::Tools
