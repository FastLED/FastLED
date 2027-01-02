/// @file id_tracker.cpp
/// @brief IdTracker under forced allocation failure (#5941).

#include "fl/channels/id_tracker.h"
#include "test.h"
#include "test_malloc_budget.h"

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("IdTracker refuses an id it cannot record, without using it up #5941") {
    fl::IdTracker tracker;
    static char objects[600];

    int refusedId = 0;
    {
        fl_test::MallocBudget deny;
        refusedId = tracker.getOrCreateId(&objects[0]);
    }
    FL_CHECK_EQ(refusedId, -1);
    int id = 0;
    FL_CHECK_FALSE(tracker.getId(&objects[0], &id));
    FL_CHECK_EQ(tracker.size(), 0u);
    FL_CHECK_EQ(tracker.getOrCreateId(&objects[0]), 0);

    const int refused = fl_test::firstRefusedKey(
        [&](int i) { return tracker.getOrCreateId(&objects[i]) >= 0; }, 1);
    FL_REQUIRE_GE(refused, 1);
    FL_CHECK_EQ(tracker.size(), static_cast<fl::size>(refused));
    int known;
    {
        fl_test::MallocBudget deny;
        known = tracker.getOrCreateId(&objects[0]);
    }
    FL_CHECK_EQ(known, 0);
    FL_CHECK_FALSE(tracker.getId(&objects[refused], &id));
    FL_CHECK_EQ(tracker.getOrCreateId(&objects[refused]), refused);
}

} // FL_TEST_FILE
