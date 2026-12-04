#ifndef _RECORD_WRITER_H_
#define _RECORD_WRITER_H_

#include "training_data.h"

#include "misc.h"

#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace Stockfish::Tools {

    // Thread safe writer of training data in the format of Fairy-Stockfish (version 2).
    // Records are written as a batch per game. After save_every records a new file is started.
    struct RecordWriter
    {
        RecordWriter(std::string filename_, const Training::Header& header_,
                     uint64_t save_every_ = std::numeric_limits<uint64_t>::max())
            : filename(with_extension(filename_)), header(header_), save_every(save_every_)
        {
            open(filename);
        }

        void write(const std::vector<Training::Record>& records)
        {
            std::lock_guard<std::mutex> lk(mutex);
            for (const auto& r : records)
            {
                writer.write(r);
                if (++count_current_file >= save_every)
                {
                    count_current_file = 0;
                    writer.close();
                    open(filename + "_" + std::to_string(++file_number));
                }
            }
        }

        void flush()
        {
            std::lock_guard<std::mutex> lk(mutex);
            writer.flush();
        }

    private:
        static std::string with_extension(const std::string& f)
        {
            const std::string ext = ".fsf";
            return f.size() >= ext.size() && f.compare(f.size() - ext.size(), ext.size(), ext) == 0 ? f : f + ext;
        }

        void open(const std::string& name)
        {
            auto out = sync_region_cout.new_region();
            out << "INFO (record_writer): Creating new data file at " << name << std::endl;
            if (!writer.open(name, header, true))
                out << "ERROR (record_writer): Cannot open " << name << std::endl;
        }

        std::string filename;
        Training::Header header;
        uint64_t save_every;
        uint64_t count_current_file = 0;
        int file_number = 0;
        Training::Writer writer;
        std::mutex mutex;
    };
}

#endif
