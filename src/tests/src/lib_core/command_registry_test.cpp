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

#include <optional>
#include <string>

#include <flecs.h>
#include <rfl/json.hpp>

#include <lib_core/commands/command_registry.h>
#include <lib_core/state/world_state.h>

namespace z13::commands_test {

struct AddCommand {
  using Command = z13::Command<std::string, "Adds two numbers.", Tags<"debug">>;

  int a {};
  int b {};
};

struct Shout {
  using Command = z13::Command<std::string, "Repeats a word.", Tags<"debug", "cheat">, CommandName<"say_loudly">>;

  std::string word;
};

struct Point {
  int x {};
  int y {};
};

struct WherePoint {
  using Command = z13::Command<Point, "Returns a point.", Tags<"cheat">>;

  int x {};
};

struct Ping {
  using Command = z13::Command<std::string, "Takes no arguments.", Tags<"debug">>;
};

struct Orphan {
  using Command = z13::Command<std::string, "Nothing handles it.", Tags<"debug">>;

  int level {};
};

class CommandRegistryTest : public testing::Test {
 protected:
  void SetUp() override {
    flecs_tools::RegisterComponents<AddCommand, Shout, WherePoint, Ping, Orphan>(world_);
    z13::CommandSystem<AddCommand>(world_, "Add", [](const AddCommand& request, ReplyOf<AddCommand>& reply) {
      reply.Succeed(std::to_string(request.a + request.b));
    });
    z13::CommandSystem<Shout>(world_, "Shout", [](const Shout& request, ReplyOf<Shout>& reply) {
      if (request.word.empty()) {
        reply.Fail("nothing to say");
      } else {
        reply.Succeed(request.word + "!");
      }
    });
    z13::CommandSystem<Ping>(world_, "Ping", [](const Ping&, ReplyOf<Ping>& reply) { reply.Succeed("pong"); });
    z13::CommandSystem<WherePoint>(world_, "WherePoint", [](const WherePoint& request, ReplyOf<WherePoint>& reply) {
      reply.Succeed(Point {.x = request.x, .y = 2});
    });
  }

  CommandResult Run(const CommandFilter& filter, std::string_view name,
                    std::initializer_list<std::pair<std::string, rfl::Generic>> fields = {}) {
    rfl::Generic::Object arguments;
    for (const auto& [field, value] : fields) {
      arguments[field] = value;
    }
    std::optional<CommandResult> reply;
    const Status submitted =
        SubmitCommand(world_, filter, name, rfl::Generic(std::move(arguments)), [&reply](CommandResult result) {
          reply = std::move(result);
        });
    if (!submitted) {
      return std::unexpected(submitted.error());
    }
    world_.progress();
    return reply.value_or(std::unexpected("no reply"));
  }

  std::string Json(const CommandResult& reply) { return reply ? rfl::json::write(*reply) : "error: " + reply.error(); }

  flecs::world world_;
  CommandFilter debug_ {.tags = {"debug"}};
  CommandFilter cheat_ {.tags = {"cheat"}};
};

TEST(CommandNameTest, TakesTheTypeNameWithoutTheSuffixInSnakeCase) {
  EXPECT_EQ(CommandNameOf("TeleportCommand"), "teleport");
  EXPECT_EQ(CommandNameOf("SetShadows"), "set_shadows");
  EXPECT_EQ(CommandNameOf("Command"), "command");
}

TEST_F(CommandRegistryTest, AHandlerAnswersAndAMissingArgumentKeepsItsDefault) {
  EXPECT_EQ(Json(Run(debug_, "add", {{"a", rfl::Generic(std::int64_t {2})}, {"b", rfl::Generic(std::int64_t {3})}})), "\"5\"");
  EXPECT_EQ(Json(Run(debug_, "add", {{"a", rfl::Generic(std::int64_t {4})}})), "\"4\"");
}

TEST_F(CommandRegistryTest, ACommandWithoutArgumentsIsAnEmptyStruct) {
  EXPECT_EQ(Json(Run(debug_, "ping")), "\"pong\"");
  EXPECT_EQ(Json(Run(debug_, "ping")), "\"pong\"") << "a second request is answered as well";
}

TEST_F(CommandRegistryTest, TypedRequestsUseTheSameHandlersAndReplyPhase) {
  std::optional<CommandResult> add;
  std::optional<CommandResult> shout;
  std::optional<CommandResult> ping;
  ASSERT_TRUE(SubmitCommand(world_, AddCommand {.a = 2, .b = 3}, [&](CommandResult result) {
    add = std::move(result);
  }));
  ASSERT_TRUE(SubmitCommand(world_, Shout {.word = "hello"}, [&](CommandResult result) {
    shout = std::move(result);
  }));
  ASSERT_TRUE(SubmitCommand(world_, Ping {}, [&](CommandResult result) {
    ping = std::move(result);
  }));
  EXPECT_FALSE(add);
  EXPECT_FALSE(shout);
  EXPECT_FALSE(ping);

  world_.progress();

  ASSERT_TRUE(add);
  ASSERT_TRUE(shout);
  ASSERT_TRUE(ping);
  EXPECT_EQ(Json(*add), "\"5\"");
  EXPECT_EQ(Json(*shout), "\"hello!\"");
  EXPECT_EQ(Json(*ping), "\"pong\"");
}

TEST_F(CommandRegistryTest, TypedRequestsWithoutHandlersAreRejectedBeforeQueueing) {
  const auto result = SubmitCommand(world_, Orphan {.level = 1}, [](CommandResult) {
    ADD_FAILURE() << "a rejected request must not receive a reply";
  });
  ASSERT_FALSE(result);
  EXPECT_EQ(result.error(), "no handler for 'orphan'");
  EXPECT_TRUE(world_.get<Commands>().pending.empty());
}

TEST_F(CommandRegistryTest, ExplicitNameReplacesTheTypesAndAHandlerCanFail) {
  EXPECT_EQ(Json(Run(debug_, "say_loudly", {{"word", rfl::Generic(std::string("hi"))}})), "\"hi!\"");
  EXPECT_EQ(Json(Run(debug_, "say_loudly", {{"word", rfl::Generic(std::string())}})), "error: nothing to say");
}

TEST_F(CommandRegistryTest, RejectsBadArgumentsAndUnknownCommandsWithAMessage) {
  EXPECT_FALSE(Run(debug_, "add", {{"a", rfl::Generic(std::string("x"))}}));
  EXPECT_NE(Run(debug_, "nothing").error().find("unknown command"), std::string::npos);
}

TEST_F(CommandRegistryTest, ATagLimitsWhatAChannelSees) {
  EXPECT_NE(Run(debug_, "where_point").error().find("unknown command"), std::string::npos);
  EXPECT_TRUE(Run(cheat_, "where_point"));
  EXPECT_TRUE(Run(cheat_, "say_loudly", {{"word", rfl::Generic(std::string("a"))}}));
  EXPECT_FALSE(Run(cheat_, "add"));
  EXPECT_FALSE(Run(CommandFilter {}, "add"));
}

TEST_F(CommandRegistryTest, AStructResultIsAnObject) {
  EXPECT_EQ(Json(Run(cheat_, "where_point", {{"x", rfl::Generic(std::int64_t {7})}})), R"({"x":7,"y":2})");
}

TEST_F(CommandRegistryTest, MoreThanOneHandlerSeesAndChangesTheReply) {
  z13::CommandSystem<AddCommand>(world_, "Double", [](const AddCommand&, ReplyOf<AddCommand>& reply) {
    reply.Succeed(reply.value + reply.value);
  });
  EXPECT_EQ(Json(Run(debug_, "add", {{"a", rfl::Generic(std::int64_t {2})}, {"b", rfl::Generic(std::int64_t {3})}})), "\"55\"");
}

TEST_F(CommandRegistryTest, ACommandWithoutAHandlerIsRefusedAndListed) {
  EXPECT_NE(Run(debug_, "orphan").error().find("no handler"), std::string::npos);
  EXPECT_EQ(CommandsWithoutHandler(world_), std::vector<std::string> {"orphan"});
}

TEST_F(CommandRegistryTest, KeepsTheDescriptionAndFieldsForTheChannels) {
  const auto& entry = world_.get<Commands>().entries.at("add");
  EXPECT_EQ(entry.description, "Adds two numbers.");
  ASSERT_EQ(entry.fields.size(), 2U);
  EXPECT_EQ(entry.fields.front().name, "a");
  EXPECT_EQ(entry.fields.front().kind, FieldKind::kInteger);
  EXPECT_EQ(world_.get<Commands>().entries.at("say_loudly").fields.front().kind, FieldKind::kText);
}

}  // namespace z13::commands_test
