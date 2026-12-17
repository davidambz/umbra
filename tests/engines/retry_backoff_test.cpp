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

#include <gtest/gtest.h>

using umbra::RetryBackoff;

TEST(RetryBackoff, StartsAtTheInitialDelay) {
    RetryBackoff backoff(2.0, 60.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 2.0);
}

TEST(RetryBackoff, DoublesUpToTheMaximum) {
    RetryBackoff backoff(2.0, 60.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 2.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 4.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 8.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 16.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 32.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 60.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 60.0);
}

TEST(RetryBackoff, ResetGoesBackToTheInitialDelay) {
    RetryBackoff backoff(2.0, 60.0);
    backoff.nextDelaySeconds();
    backoff.nextDelaySeconds();
    backoff.reset();
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 2.0);
}

TEST(RetryBackoff, AMaximumBelowTheInitialDelayIsRaisedToIt) {
    RetryBackoff backoff(5.0, 1.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 5.0);
    EXPECT_DOUBLE_EQ(backoff.nextDelaySeconds(), 5.0);
}
