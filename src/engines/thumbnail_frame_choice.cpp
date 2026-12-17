// Umbra
// Copyright (C) 2026 David Ambrozio
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "engines/thumbnail_frame_choice.h"

namespace umbra {

double averageLuma(const std::uint8_t* bgra, std::size_t byteCount, std::size_t sampleStep) {
    const std::size_t pixels = byteCount / 4;
    if (bgra == nullptr || pixels == 0) {
        return 0.0;
    }
    if (sampleStep == 0) {
        sampleStep = 1;
    }
    double sum = 0.0;
    std::size_t samples = 0;
    for (std::size_t pixel = 0; pixel < pixels; pixel += sampleStep) {
        const std::uint8_t* p = bgra + pixel * 4;
        sum += 0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2];
        ++samples;
    }
    return sum / (static_cast<double>(samples) * 255.0);
}

std::vector<std::int64_t> thumbnailCandidatePositions(std::int64_t duration100ns) {
    if (duration100ns <= 0) {
        return {0};
    }
    return {0, duration100ns / 10, duration100ns / 4, duration100ns / 2};
}

}  // namespace umbra
