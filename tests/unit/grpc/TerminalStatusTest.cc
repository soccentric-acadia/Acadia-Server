// tests/unit/grpc/TerminalStatusTest.cc — IVV-021: terminal batch state maps to
// the persisted run status (never always "completed").
#include "grpc_server/ClientServiceImpl.h"

#include <gtest/gtest.h>

using acadia::grpc::terminal_run_status;

TEST(TerminalStatusTest, CompletedMapsToCompleted)
{
    EXPECT_EQ(terminal_run_status(acadia::stream::COMPLETED), "completed");
}

TEST(TerminalStatusTest, FailedMapsToFailed)
{
    EXPECT_EQ(terminal_run_status(acadia::stream::FAILED), "failed");
}

TEST(TerminalStatusTest, CancelledMapsToCancelled)
{
    EXPECT_EQ(terminal_run_status(acadia::stream::CANCELLED), "cancelled");
}

TEST(TerminalStatusTest, UnknownDefaultsToCompleted)
{
    EXPECT_EQ(terminal_run_status(acadia::stream::RUNNING), "completed");
}
