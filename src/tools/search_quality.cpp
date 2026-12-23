#include "search_quality.h"

#include "thread.h"
#include "position.h"
#include "search.h"
#include "tt.h"
#include "uci.h"

#include "nnue/evaluate_nnue.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace Stockfish::Tools {

    // Usage:
    //   search_quality input <fen file> output <csv file> [nodes N] [depth D]
    //                  [clear_tt 0|1] [clear_history 0|1] [shard k] [shards n]
    // The FEN file contains one FEN per line (optionally prefixed with "fen ").
    // Searches are run single-threaded on the main thread exactly like in
    // generate_training_data (Search::search(pos, depth, 1, nodes)), i.e. the
    // node limit is checked between iterations only.
    void search_quality(std::istringstream& is)
    {
        std::string input, output, token;
        uint64_t nodes = 0;
        int depth = 1;
        bool clear_tt = true, clear_history = false;
        size_t shard = 0, shards = 1;

        while (is >> token)
        {
            if (token == "input") is >> input;
            else if (token == "output") is >> output;
            else if (token == "nodes") is >> nodes;
            else if (token == "depth") is >> depth;
            else if (token == "clear_tt") is >> clear_tt;
            else if (token == "clear_history") is >> clear_history;
            else if (token == "shard") is >> shard;
            else if (token == "shards") is >> shards;
            else
            {
                std::cout << "ERROR: Unknown option " << token << std::endl;
                return;
            }
        }

        std::ifstream in(input);
        if (!in)
        {
            std::cout << "ERROR: cannot open " << input << std::endl;
            return;
        }

        std::vector<std::string> fens;
        std::string line;
        while (std::getline(in, line))
        {
            if (line.rfind("fen ", 0) == 0)
                line = line.substr(4);
            if (!line.empty())
                fens.push_back(line);
        }

        std::ofstream out(output);
        out << "idx,value,value_adj,bestmove,nodes,depth,time_us\n";

        Eval::NNUE::verify();
        Threads.main()->ponder = false;
        Threads.stop = false;

        Thread* th = Threads.main();
        StateInfo si;
        const Variant* v = variants.find(Options["UCI_Variant"])->second;

        auto total_start = std::chrono::steady_clock::now();
        uint64_t total_nodes = 0;
        size_t n = 0;

        for (size_t i = 0; i < fens.size(); ++i)
        {
            if (i % shards != shard)
                continue;

            if (clear_tt)
                TT.clear();
            if (clear_history)
                th->clear();

            Position& pos = th->rootPos;
            pos.set(v, fens[i], Options["UCI_Chess960"], &si, th);

            auto start = std::chrono::steady_clock::now();
            auto [value, pv] = Search::search(pos, depth, 1, nodes);
            auto end = std::chrono::steady_clock::now();

            uint64_t searched = th->nodes.load(std::memory_order_relaxed);
            total_nodes += searched;
            ++n;

            // Same adjustment as in generate_training_data for check counting variants
            Value value_adj = value;
            if (pos.check_counting())
                value_adj -=  6 * 1200 / (5 * pos.checks_remaining( pos.side_to_move()))
                            - 6 * 1200 / (5 * pos.checks_remaining(~pos.side_to_move()));

            out << i << ',' << value << ',' << value_adj << ','
                << (pv.empty() ? std::string("none") : UCI::move(pos, pv[0])) << ','
                << searched << ',' << th->completedDepth << ','
                << std::chrono::duration_cast<std::chrono::microseconds>(end - start).count()
                << '\n';
        }

        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - total_start).count();
        std::cout << "INFO: search_quality finished: positions " << n
                  << " nodes " << total_nodes << " seconds " << secs << std::endl;
    }
}
