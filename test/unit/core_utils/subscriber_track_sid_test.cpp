#include "subscriber_track_sid.h"

#include <gtest/gtest.h>

namespace livekit::core::detail {
namespace {

TEST(SubscriberTrackSidTest, UsesCurrentPackedSidWhenReceiverRetainsFirstTrackId) {
	EXPECT_EQ(ResolveSubscriberTrackSid({}, "1", {"PA_room|TR_first"}, "TR_first"), "TR_first");
	EXPECT_EQ(ResolveSubscriberTrackSid({}, "1", {"PA_room|TR_second"}, "TR_first"), "TR_second");
	EXPECT_EQ(ResolveSubscriberTrackSid({{"1", ""}}, "1", {"PA_room|TR_third"}, "TR_first"),
	          "TR_third");
}

TEST(SubscriberTrackSidTest, PrefersExplicitMappingForThisMid) {
	EXPECT_EQ(ResolveSubscriberTrackSid({{"1", "TR_mapped"}}, "1", {"PA_room|TR_packed"}, "TR_old"),
	          "TR_mapped");
	EXPECT_EQ(ResolveSubscriberTrackSid({{"2", "TR_other"}}, "1", {"PA_room|TR_packed"}, "TR_old"),
	          "TR_packed");
}

TEST(SubscriberTrackSidTest, PreservesTrackIdForMissingGroupedOrAmbiguousStreams) {
	EXPECT_EQ(ResolveSubscriberTrackSid({}, std::nullopt, {}, "TR_native"), "TR_native");
	for (const auto* stream : {"PA_user", "PA_user|camera", "PA_user|screen", "PA_user|TR_",
	                           "PA_user|TR_x|extra", "|TR_x", "other|TR_x"}) {
		EXPECT_EQ(ResolveSubscriberTrackSid({}, "1", {stream}, "TR_native"), "TR_native") << stream;
	}
	EXPECT_EQ(ResolveSubscriberTrackSid({}, "1", {"PA_a|TR_x", "PA_a|TR_y"}, "TR_native"),
	          "TR_native");
}

} // namespace
} // namespace livekit::core::detail
