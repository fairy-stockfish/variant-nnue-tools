#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

#include "engine.h"
#include "evaluate.h"
#include "misc.h"
#include "movegen.h"
#include "position.h"
#include "types.h"
#include "uci.h"
#include "variant.h"

#include "convert.h"
#include "hooks.h"
#include "packed_sfen.h"
#include "puzzle_generator.h"
#include "stats.h"
#include "tools_common.h"
#include "tools_search.h"
#include "training_data_generator.h"
#include "training_data_generator_nonpv.h"
#include "transform.h"
#include "validate_training_data.h"

using namespace std;

namespace Stockfish::Tools {

namespace {

// --------------------
// Call qsearch(),search() directly for testing
// --------------------

void qsearch_cmd(Position& pos, istringstream&) {
    cout << "qsearch : ";
    auto pv = Tools::qsearch(pos);
    cout << "Value = " << pv.first << " , " << UCI::value(pv.first) << " , PV = ";
    for (auto m : pv.second)
        cout << UCI::move(pos, m) << " ";
    cout << endl;
}

void search_cmd(Position& pos, istringstream& is) {
    string token;
    int    depth    = 1;
    int    multi_pv = int(Options["MultiPV"]);
    while (is >> token)
    {
        if (token == "depth")
            is >> depth;
        if (token == "multipv")
            is >> multi_pv;
    }

    cout << "search depth = " << depth << " , multi_pv = " << multi_pv << " : ";
    auto pv = Tools::search(pos, depth, multi_pv);
    cout << "Value = " << pv.first << " , " << UCI::value(pv.first) << " , PV = ";
    for (auto m : pv.second)
        cout << UCI::move(pos, m) << " ";
    cout << endl;
}

void search_mcts_cmd(Position& pos, istringstream& is) {
    string token;
    int    nodes             = 1000;
    int    leafDepth         = 3;
    float  explorationFactor = 0.25f;
    while (is >> token)
    {
        if (token == "nodes")
            is >> nodes;
        if (token == "leaf_depth")
            is >> leafDepth;
        if (token == "exploration_factor")
            is >> explorationFactor;
    }

    cout << "search nodes = " << nodes << " , leaf_depth = " << leafDepth << " :\n";
    auto continuations = MCTS::search_mcts_multipv(pos, nodes, leafDepth, explorationFactor);
    for (auto&& [numVisits, value, actionValue, pv] : continuations)
    {
        cout << "NumVisits = " << numVisits << " , Value = " << UCI::value(value)
             << " , ActionValue = " << actionValue << " , PV = ";
        for (auto m : pv)
            cout << UCI::move(pos, m) << " ";
        cout << endl;
    }
    cout << endl;
}

// write_trainer_config() writes the variant.h and variant.py for the trainer
void write_trainer_config(istringstream& is) {
    string variant = Options["UCI_Variant"];
    string path    = "";

    is >> variant;
    ostream* varianth  = &std::cerr;
    ostream* variantpy = &std::cerr;
    ofstream out1;
    ofstream out2;
    if (std::getline(is >> std::ws, path) && !path.empty())
    {
        path.erase(path.find_last_not_of(" \t\n\r\f\v") + 1);
        out1.open(path + "/variant.h");
        out2.open(path + "/variant.py");
        if (out1.is_open())
            varianth = &out1;
        if (out2.is_open())
            variantpy = &out2;
    }

    if (variants.find(variant) == variants.end())
    {
        std::cerr << "No such variant: " << variant << std::endl;
        return;
    }

    const Variant* v = variants.find(variant)->second;
    std::cerr << "Writing config for variant " + variant << std::endl;

    const int dataSize = (v->maxFile + 1) * (v->maxRank + 1) + v->nnueMaxPieces * 5
                             + popcount(v->pieceTypes) * 2 * 5 + 50
                           > 512
                         ? 1024
                         : 512;

    if (dataSize > DATA_SIZE)
        std::cerr << std::endl
                  << "Warning: Recommended training data size " << dataSize
                  << " not compatible with current version. "
                  << "Please recompile with largedata=yes" << std::endl
                  << std::endl;

    if (out1.is_open())
        std::cerr << "Writing variant.h to " << path << std::endl;
    else
        std::cerr << "---------------- variant.h ---------------------" << std::endl;
    *varianth << "#define FILES " << v->maxFile + 1 << std::endl
              << "#define RANKS " << v->maxRank + 1 << std::endl
              << "#define PIECE_TYPES " << popcount(v->pieceTypes) << std::endl
              << "#define PIECE_COUNT " << v->nnueMaxPieces << std::endl
              << "#define POCKETS " << (v->nnueUsePockets ? "true" : "false") << std::endl
              << "#define KING_SQUARES " << nnue_king_squares(v) << std::endl
              << "#define HAS_KING " << (nnue_king(v) != NO_PIECE_TYPE ? 1 : 0) << std::endl
              // Same condition as in HalfKAv2Variants::orient()
              << "#define FLIP_BLACK " << (v->flagRegion[BLACK] & Rank8BB ? 0 : 1) << std::endl
              << "#define DATA_SIZE " << DATA_SIZE << std::endl;

    if (out1.is_open())
    {
        out1.close();
    }

    if (out2.is_open())
        std::cerr << "Writing variant.py to " << path << std::endl;
    else
        std::cerr << "---------------- variant.py --------------------" << std::endl;
    *variantpy << "RANKS = " << v->maxRank + 1 << std::endl
               << "FILES = " << v->maxFile + 1 << std::endl
               << "SQUARES = RANKS * FILES" << std::endl
               << "KING_SQUARES = " << nnue_king_squares(v) << std::endl
               << "PIECE_TYPES = " << popcount(v->pieceTypes) << std::endl
               << "PIECES = 2 * PIECE_TYPES" << std::endl
               << "USE_POCKETS = " << (v->nnueUsePockets ? "True" : "False") << std::endl
               << "POCKETS = 2 * FILES if USE_POCKETS else 0" << std::endl
               << std::endl
               << "PIECE_VALUES = {" << std::endl;
    for (PieceSet ps = v->pieceTypes; ps;)
    {
        PieceType pt = pop_lsb(ps);
        if (pt != nnue_king(v))
            *variantpy << "  " << piece_index(v, pt) + 1 << ": " << PieceValue[MG][pt] << ","
                       << std::endl;
    }
    *variantpy << "}" << std::endl;

    if (out2.is_open())
    {
        out2.close();
    }
}

}  // namespace


void init_options(UCI::OptionsMap& o) {

    // The following two options have no effect and are kept for compatibility
    o["SkipLoadingEval"] << UCI::Option(false);
    o["EvalSaveDir"] << UCI::Option("evalsave");
    // Prune at shallow depth on PV nodes. False is recommended when using fixed depth search.
    o["PruneAtShallowDepth"] << UCI::Option(
      true, [](const UCI::Option& opt) { pruneAtShallowDepth = int(opt) != 0; });
    // Enable transposition table.
    o["EnableTranspositionTable"] << UCI::Option(
      true, [](const UCI::Option& opt) { enableTranspositionTable = int(opt) != 0; });
}


bool process_command(const string& token, istringstream& is, Position& pos) {

    const pair<const char*, void (*)(istringstream&)> commands[] = {
      {"generate_training_data", generate_training_data},
      {"generate_training_data_nonpv", generate_training_data_nonpv},
      {"generate_puzzles", generate_puzzles},
      {"convert", convert},
      {"validate_training_data", validate_training_data},
      {"convert_bin", convert_bin},
      {"convert_plain", convert_plain},
      {"convert_epd", convert_epd},
      {"convert_bin_from_pgn_extract", convert_bin_from_pgn_extract},
      {"transform", transform},
      {"gather_statistics", Stats::gather_statistics},
      {"trainer_config", write_trainer_config}};

    const pair<const char*, void (*)(Position&, istringstream&)> positionCommands[] = {
      {"qsearch", qsearch_cmd}, {"search", search_cmd}, {"search_mcts", search_mcts_cmd}};

    // The commands use the search threads and their positions
    for (const auto& [name, command] : commands)
        if (token == name)
        {
            mainEngine->wait_for_search_finished();
            command(is);
            return true;
        }

    for (const auto& [name, command] : positionCommands)
        if (token == name)
        {
            mainEngine->wait_for_search_finished();
            // Search synchronously on the main search thread
            Threads.run_on_thread(0, [&, command = command]() {
                Threads.stop = Threads.abort = false;
                SearchThread th(*Threads.main_thread()->worker);
                th.prepare();

                // The position of the engine does not belong to a thread. Set it up like
                // ThreadPool::start_thinking(), i.e., including the history of the game.
                StateInfo st;
                Position& rootPos = th.root_pos();
                rootPos.set(pos.variant(), pos.fen(), pos.is_chess960(), &st, &th.worker());
                st = *pos.state();

                command(rootPos, is);
            });
            Threads.wait_on_thread(0);
            return true;
        }

    if (token == "tasktest")
    {
        mainEngine->wait_for_search_finished();
        execute_with_workers([](auto& th) { sync_cout << th.id() << sync_endl; });
        return true;
    }

    return false;
}

}  // namespace Stockfish::Tools
