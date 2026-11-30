#include <gtest/gtest.h>

#include "castle/core/traits.hpp"
#include "castle_ext/io/file/file.hpp"

#if CASTLE_USING_POSIX_APIS
    #include <unistd.h>
#endif

namespace
{

using castle::io::file::basic_file;
using castle::io::file::file_config;

TEST(FileUmbrella, SelectsPlatformFileImplementation)
{
#if CASTLE_USING_ZEPHYR
    static_assert(castle::is_same<basic_file, castle::io::file::zephyr_file>::value,
                  "basic_file must alias zephyr_file on Zephyr");
    EXPECT_EQ(castle::io::file::file_available, castle::io::file::zephyr_file_available);
#else
    static_assert(castle::is_same<basic_file, castle::io::file::linux_file>::value,
                  "basic_file must alias linux_file on non-Zephyr targets");
    EXPECT_EQ(castle::io::file::file_available, castle::io::file::linux_file_available);
#endif
    basic_file file;
    EXPECT_FALSE(file.is_open());
    EXPECT_EQ(file.native_handle(), -1);
}

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
TEST(FileUmbrella, BasicFileRoundTripsThroughUmbrella)
{
    const char* path = "/tmp/castle_file_umbrella_test.bin";
    (void)::unlink(path);

    basic_file file;
    ASSERT_EQ(file.open(file_config(path, true, true, true, true)), castle::status::ok);
    const char tx[] = {'O', 'K'};
    castle::size_type count = 0U;
    ASSERT_EQ(file.write_all(tx, sizeof(tx), count), castle::status::ok);
    EXPECT_EQ(count, sizeof(tx));
    ASSERT_EQ(file.close(), castle::status::ok);
    (void)::unlink(path);
}
#endif

} // namespace
