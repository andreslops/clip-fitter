#pragma once
#include <algorithm>
#include <string>
#include <vector>

#include "core/util.h"

namespace core {

// Which audio tracks to keep, how loud, and whether to merge them into one.
struct AudioMix {
    std::vector<bool> keep;             // whether each source track goes into the copy
    std::vector<double> volume;         // volume of each track (1 = unchanged), applied before mixing
    double master = 1.0;                // volume applied to everything that is kept
    bool mix = true;                    // merge the kept tracks into one (on unless turned off)

    AudioMix() = default;
    explicit AudioMix(size_t tracks) : keep(tracks, true), volume(tracks, 1.0) {}

    int TrackCount() const { return (int)keep.size(); }

    // Source track numbers (from 0) that are kept.
    std::vector<int> Kept() const {
        std::vector<int> kept;
        for (int i = 0; i < TrackCount(); ++i)
            if (keep[i]) kept.push_back(i);
        return kept;
    }

    // How many audio tracks the copy will have.
    int OutputTracks() const {
        int kept = (int)Kept().size();
        return mix ? std::min(kept, 1) : kept;
    }

    // A value that changes whenever the audio of the copy would change.
    std::wstring Key() const {
        std::wstring key;
        for (int i = 0; i < TrackCount(); ++i) key += keep[i] ? L"1," : L"0,";
        for (double v : volume) key += Format(L"|%.4f", v);
        return key + Format(L"|%.4f|%d", master, mix ? 1 : 0);
    }
};

}  // namespace core
