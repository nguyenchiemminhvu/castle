#include <gtest/gtest.h>

#include "castle_ext/io/file/zephyr_file.hpp"

namespace
{

using castle::io::file::file_config;
using castle::io::file::seek_origin;
using castle::io::file::zephyr_file;

#if !(CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM))

TEST(ZephyrFile, DisabledBuildReportsUnsupportedAndNotConfigured)
{
    EXPECT_FALSE(castle::io::file::zephyr_file_available);

    zephyr_file file;
    EXPECT_FALSE(file.is_open());
    EXPECT_EQ(file.native_handle(), -1);

    int err = 42;
    EXPECT_EQ(file.open(file_config(), &err), castle::status::invalid_argument);
    EXPECT_EQ(err, 0);

    err = 42;
    EXPECT_EQ(file.open(file_config("/lfs/test.bin", true, true, true), &err),
              castle::status::unsupported);
    EXPECT_EQ(err, 0);
    EXPECT_FALSE(file.is_open());

    castle::size_type count = 99U;
    char byte = 'a';
    int64_t pos = 0;
    EXPECT_EQ(file.read_some(&byte, 1U, count), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(file.read_exact(&byte, 1U, count), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(file.write_some(&byte, 1U, count), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(file.write_all(&byte, 1U, count), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(file.seek(0, seek_origin::begin, pos), castle::status::not_configured);
    EXPECT_EQ(pos, -1);
    EXPECT_EQ(file.tell(pos), castle::status::not_configured);
    EXPECT_EQ(file.size(pos), castle::status::not_configured);
    EXPECT_EQ(file.truncate(0), castle::status::not_configured);
    EXPECT_EQ(file.sync(), castle::status::not_configured);
    EXPECT_EQ(file.close(), castle::status::not_configured);
}

TEST(ZephyrFile, DisabledBuildReportsSystemErrorForEveryOperation)
{
    zephyr_file file;

    int err = 42;
    EXPECT_EQ(file.open(file_config("/lfs/test.bin", true, true, true)), castle::status::unsupported);
    EXPECT_EQ(file.open(file_config("/lfs/test.bin", true, true, true), &err), castle::status::unsupported);
    EXPECT_EQ(err, 0);

    err = 42;
    EXPECT_EQ(file.close(&err), castle::status::not_configured);
    EXPECT_EQ(err, 0);

    castle::size_type count = 99U;
    char byte = 'a';
    int64_t pos = 0;
    err = 42;
    EXPECT_EQ(file.read_some(&byte, 1U, count, &err), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.read_exact(&byte, 1U, count, &err), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.write_some(&byte, 1U, count, &err), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.write_all(&byte, 1U, count, &err), castle::status::not_configured);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.seek(0, seek_origin::begin, pos, &err), castle::status::not_configured);
    EXPECT_EQ(pos, -1);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.tell(pos, &err), castle::status::not_configured);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.size(pos, &err), castle::status::not_configured);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.truncate(0, &err), castle::status::not_configured);
    EXPECT_EQ(err, 0);
    err = 42;
    EXPECT_EQ(file.sync(&err), castle::status::not_configured);
    EXPECT_EQ(err, 0);
}

#endif

} // namespace
