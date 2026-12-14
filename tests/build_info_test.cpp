#include "rialtix/build_info.hpp"

#include <gtest/gtest.h>

namespace {

// Reports and the Phase 2 job cache rely on every binary knowing exactly how it was built.
TEST(BuildInfo, IdentifiesTheBuild) {
    EXPECT_FALSE(rialtix::build_info::git_commit.empty());
    EXPECT_FALSE(rialtix::build_info::build_type.empty());
    EXPECT_FALSE(rialtix::build_info::compiler.empty());
}

}  // namespace
