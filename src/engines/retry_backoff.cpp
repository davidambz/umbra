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

#include "engines/retry_backoff.h"

#include <algorithm>

namespace umbra {

RetryBackoff::RetryBackoff(double initialSeconds, double maxSeconds)
    : initialSeconds_(initialSeconds),
      maxSeconds_(std::max(initialSeconds, maxSeconds)),
      nextSeconds_(initialSeconds) {}

double RetryBackoff::nextDelaySeconds() {
    const double delay = nextSeconds_;
    nextSeconds_ = std::min(nextSeconds_ * 2.0, maxSeconds_);
    return delay;
}

void RetryBackoff::reset() { nextSeconds_ = initialSeconds_; }

}  // namespace umbra
