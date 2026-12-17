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

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace umbra {

// Which frame of a video becomes its thumbnail (and lock-screen image).
// Plenty of videos — anything downloaded from a site especially — open on
// a black frame: a fade-in, a rating card, a studio logo. So the first
// frame is only used if it actually shows something; otherwise a few
// points further in are tried, and the brightest one wins.

// Average luma (0..1, Rec. 601 weights) of a BGRA frame, sampling every
// stride-th pixel so a 4K frame doesn't cost a full pass. 0 for an empty
// frame.
double averageLuma(const std::uint8_t* bgra, std::size_t byteCount, std::size_t sampleStep = 7);

// Below this a frame reads as black in a small preview.
inline constexpr double kDarkFrameLuma = 0.08;

inline bool isDarkFrame(double luma) { return luma < kDarkFrameLuma; }

// Where to look, in 100-ns units (Media Foundation's): the start, then
// 10%, 25% and 50% of the way in. Just the start when the duration is
// unknown (0 or negative).
std::vector<std::int64_t> thumbnailCandidatePositions(std::int64_t duration100ns);

}  // namespace umbra
