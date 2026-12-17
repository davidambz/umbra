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

namespace umbra {

// Exponential backoff for retrying something that may keep failing for a
// long time — VideoEngine reopening an audio output (#119) on a machine
// that has none, where every attempt costs a synchronous source-reader +
// device activation on the render thread. Pure logic, unit-tested in
// retry_backoff_test.cpp.
class RetryBackoff {
   public:
    // Delays start at initialSeconds and double on every call to
    // nextDelaySeconds(), never exceeding maxSeconds.
    RetryBackoff(double initialSeconds, double maxSeconds);

    // The delay to wait before the next attempt; grows the one after it.
    double nextDelaySeconds();
    // Back to initialSeconds — after a success, or when something changed
    // that makes an immediate retry worthwhile.
    void reset();

   private:
    double initialSeconds_;
    double maxSeconds_;
    double nextSeconds_;
};

}  // namespace umbra
