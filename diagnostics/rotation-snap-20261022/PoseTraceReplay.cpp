#include "Animation/PoseMath.h"
#include "Animation/PoseTrace.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>

// Offline reproduction using the exact pre-stamp matrices, base and weights.
// First verify the reconstructed old path against every original output slot;
// only then is the candidate output meaningful as a counterfactual replay.
int main(int argc, char** argv)
{
    if (argc != 3) return 2;
    using namespace OSF::Animation;
    std::ifstream input(argv[1], std::ios::binary);
    std::ofstream output(argv[2], std::ios::binary);
    if (!input || !output) return 2;
    using Matrix = std::array<float, 16>;
    std::array<PoseMath::OverrideBlendState, 9> continuity{};
    std::array<Matrix, 9> lastOld{}, lastFixed{}, snapshotOld{}, snapshotFixed{};
    std::array<bool, 9> driven{}, snapshotDriven{};
    std::uint64_t graph = 0, playback = 0;
    unsigned records = 0, compared = 0, mismatches = 0;
    float maximumError = 0;
    PoseTrace::Record record;
    while (input.read(reinterpret_cast<char*>(&record), sizeof(record))) {
        ++records;
        if (record.graph != graph) {
            driven.fill(false);
            playback = 0;
            graph = record.graph;
        }
        if (record.playback != playback) {
            snapshotOld = lastOld;
            snapshotFixed = lastFixed;
            snapshotDriven = driven;
            continuity.fill({});
            playback = record.playback;
        }
        for (std::size_t i = 0; i < record.joints.size(); ++i) {
            auto& joint = record.joints[i];
            if (record.status != 2 || !(joint.flags & 8)) continue;
            Matrix old = joint.input, fixed = joint.input;
            const bool bound = joint.binding != UINT16_MAX;
            const bool snapshot = record.phase == 1 && snapshotDriven[i];
            const float strength = record.poseWeight * joint.weight;
            const float* base = (joint.flags & 16) ? joint.usedBase.data() : nullptr;
            bool written = false;
            if (bound) {
                written = PoseMath::WriteOverrideTransition(old.data(), base, joint.authored.data(),
                    snapshot ? snapshotOld[i].data() : nullptr, record.transitionWeight, strength);
                PoseMath::WriteOverrideTransition(fixed.data(), base, joint.authored.data(),
                    snapshot ? snapshotFixed[i].data() : nullptr, record.transitionWeight, strength, &continuity[i]);
            }
            float error = 0;
            for (unsigned j = 0; j < 16; ++j) error = std::max(error, std::abs(old[j] - joint.output[j]));
            maximumError = std::max(maximumError, error);
            ++compared;
            if (error > 0.0001f) {
                if (++mismatches <= 5) std::cerr << "Mismatch sample " << record.sequence << " joint " << i << ": " << error << '\n';
            }
            driven[i] = written && (strength > 0 || (snapshot && (record.transitionWeight < 1 || !base)));
            lastOld[i] = joint.output;
            lastFixed[i] = fixed;
            joint.output = fixed;
        }
        output.write(reinterpret_cast<const char*>(&record), sizeof(record));
    }
    std::cout << "Records " << records << ", original slots compared " << compared
              << ", mismatches " << mismatches << ", maximum element error " << maximumError << '\n';
    return mismatches || input.gcount() != 0 || !output ? 1 : 0;
}
