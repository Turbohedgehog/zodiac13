/*
 * Copyright 2026 Ivan Kulenko / Zodiac13
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://apache.org
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <utility>
#include <vector>

#include <station_graph/route_nodes.h>

namespace z13::editor::graph {
namespace {

RouteNode Node(std::string id) {
  return {.id = std::move(id)};
}

TEST(RouteNodesTest, ForkRequiresAnExplicitChoiceAndPreservesDestinationOrder) {
  const Route source {.id = "route",
                      .nodes = {Node("start"), Node("left"), Node("right")},
                      .links = {{"start", "left"}, {"start", "right"}},
                      .profile_width = 2.0,
                      .profile_height = 3.0};
  const std::array choices {RouteLink {"start", "right"}};

  const RouteSelection selection = SelectRoute(source, "start", 1, choices);

  EXPECT_TRUE(selection.error.empty());
  ASSERT_EQ(selection.branches.size(), 1U);
  EXPECT_EQ(selection.branches.front().destinations, (std::vector<std::string> {"left", "right"}));
  ASSERT_EQ(selection.route.nodes.size(), 2U);
  EXPECT_EQ(selection.route.nodes.back().id, "right");
  ASSERT_EQ(selection.route.links.size(), 1U);
  EXPECT_EQ(selection.route.links.front(), (RouteLink {"start", "right"}));
  EXPECT_EQ(selection.route.profile_width, source.profile_width);
  EXPECT_EQ(selection.route.profile_height, source.profile_height);
}

TEST(RouteNodesTest, OverrunRetainsTheVisitedPrefix) {
  const Route source {.nodes = {Node("start"), Node("end")}, .links = {{"start", "end"}}};

  const RouteSelection selection = SelectRoute(source, "start", 2, {});

  EXPECT_FALSE(selection.error.empty());
  ASSERT_EQ(selection.route.nodes.size(), 2U);
  EXPECT_EQ(selection.route.nodes.back().id, "end");
  ASSERT_EQ(selection.route.links.size(), 1U);
}

TEST(RouteNodesTest, RepeatingANodeRetainsTheAcyclicPrefix) {
  const Route source {.nodes = {Node("start"), Node("middle")},
                      .links = {{"start", "middle"}, {"middle", "start"}}};

  const RouteSelection selection = SelectRoute(source, "start", 2, {});

  EXPECT_FALSE(selection.error.empty());
  ASSERT_EQ(selection.route.nodes.size(), 2U);
  EXPECT_EQ(selection.route.nodes.back().id, "middle");
  ASSERT_EQ(selection.route.links.size(), 1U);
}

}  // namespace
}  // namespace z13::editor::graph
