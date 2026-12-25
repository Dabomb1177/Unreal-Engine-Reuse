#include "Core/WorldPersistCore.h"
#include "coretest.h"

using namespace reuse::worldpersist;

TEST(StaysInRange)
{
	BoundedValue Value(0, 10);
	EXPECT(Value.Set(25));
	EXPECT_EQ(Value.Get(), 10);
	EXPECT(!Value.Set(99));
}

TEST(StartsInsideItsRange)
{
	EXPECT_EQ(BoundedValue(5, 10).Get(), 5);
	EXPECT_EQ(BoundedValue(10, -10).Get(), 0);
}
