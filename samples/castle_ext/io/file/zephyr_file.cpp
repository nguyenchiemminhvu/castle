#include <assert.h>

#include "castle_ext/io/file/zephyr_file.hpp"

int main()
{
    castle::io::file::zephyr_file file;
    const castle::io::file::file_config cfg("/lfs/sample.bin", true, true, true, true);
    assert(castle::io::file::validate_config(cfg) == castle::status::ok);

#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
    // On a Zephyr target with a mounted filesystem, open and access the file:
    // assert(file.open(cfg) == castle::status::ok);
    // assert(file.close() == castle::status::ok);
    assert(!file.is_open());
#else
    assert(!castle::io::file::zephyr_file_available);
    assert(file.open(cfg) == castle::status::unsupported);
    assert(!file.is_open());
#endif
    return 0;
}
