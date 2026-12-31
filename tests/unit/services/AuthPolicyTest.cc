// tests/unit/services/AuthPolicyTest.cc — BUG-087: password/role policy coverage.
#include "rest_api/AccessControl.h"
#include "rest_api/HttpErrors.h"
#include "util/Errors.h"
#include "util/Uuid.h"
#include <drogon/HttpRequest.h>
#include <gtest/gtest.h>

using namespace acadia;

TEST(AuthPolicyTest, ValidUuid)
{
    EXPECT_TRUE(util::is_valid_uuid("123e4567-e89b-12d3-a456-426614174000"));
    EXPECT_FALSE(util::is_valid_uuid("not-a-uuid"));
    EXPECT_FALSE(util::is_valid_uuid(""));
}

TEST(AuthPolicyTest, ValidModes)
{
    EXPECT_TRUE(rest::is_valid_mode("single_shot"));
    EXPECT_TRUE(rest::is_valid_mode("long_term"));
    EXPECT_TRUE(rest::is_valid_mode("monitoring"));
    EXPECT_TRUE(rest::is_valid_mode("event_based"));
    EXPECT_FALSE(rest::is_valid_mode("long_run"));
    EXPECT_FALSE(rest::is_valid_mode("bogus"));
}

TEST(AuthPolicyTest, ParseIntParamClamps)
{
    EXPECT_EQ(rest::parse_int_param("", 5, 0, 100), 5);
    EXPECT_EQ(rest::parse_int_param("abc", 5, 0, 100), 5);
    EXPECT_EQ(rest::parse_int_param("-3", 5, 0, 100), 0);
    EXPECT_EQ(rest::parse_int_param("9999", 5, 0, 100), 100);
    EXPECT_EQ(rest::parse_int_param("50", 5, 0, 100), 50);
}

TEST(AuthPolicyTest, ParseDoubleParamSafe)
{
    EXPECT_DOUBLE_EQ(rest::parse_double_param("2.5", 1.0), 2.5);
    EXPECT_DOUBLE_EQ(rest::parse_double_param("nope", 1.0), 1.0);
}

TEST(AuthPolicyTest, HasRole)
{
    auto req = drogon::HttpRequest::newHttpRequest();
    req->getAttributes()->insert("role", std::string{"viewer"});
    EXPECT_FALSE(rest::has_role(req, {"admin", "operator"}));
    EXPECT_TRUE(rest::has_role(req, {"viewer"}));
    req->getAttributes()->insert("role", std::string{"admin"});
    EXPECT_TRUE(rest::has_role(req, {"admin"}));
}
