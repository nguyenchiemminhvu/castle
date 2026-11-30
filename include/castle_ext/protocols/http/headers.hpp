// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file headers.hpp
 * @brief Fixed-capacity, owning collection of HTTP header fields.
 *
 * Capacities are template parameters, so a collection never allocates. Names are matched
 * case-insensitively and every field is validated against RFC 9110 syntax when it is stored.
 *
 * @code
 * castle::protocols::http::basic_headers<8U, 32U, 128U> headers;
 *
 * headers.add("Accept", "text/plain");
 * headers.set("accept", "application/json");   // replaces the existing field
 * castle::dsa::string_view accept = headers.get("ACCEPT");
 * @endcode
 */
#ifndef CASTLE_EXT_PROTOCOLS_HTTP_HEADERS_HPP
#define CASTLE_EXT_PROTOCOLS_HTTP_HEADERS_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/types.hpp"
#include "castle/core/status.hpp"
#include "castle_ext/protocols/http/types.hpp"

namespace castle
{
namespace protocols
{
namespace http
{

/** @brief Owning, compile-time bounded collection of HTTP fields. */
template <size_type MaxHeaders = 16U,
          size_type MaxNameSize = 64U,
          size_type MaxValueSize = 256U>
class basic_headers
{
public:
    using size_type = castle::size_type;

private:
    /** @brief Fixed storage for one NUL-terminated field. */
    struct field
    {
        char name[MaxNameSize + 1U]{};
        char value[MaxValueSize + 1U]{};
        size_type name_size = 0U;
        size_type value_size = 0U;
    };

    static_assert(MaxHeaders > 0U, "HTTP header capacity must be non-zero");
    static_assert(MaxNameSize > 0U, "HTTP header-name capacity must be non-zero");
    static_assert(MaxValueSize > 0U, "HTTP header-value capacity must be non-zero");

public:
    /** @brief Constructs an empty collection. */
    basic_headers() CASTLE_DEFAULT;

    /** @brief Removes every field. */
    void clear() CASTLE_NOEXCEPT { size_ = 0U; }

    /** @brief Returns the number of stored fields. */
    size_type size() CASTLE_CONST CASTLE_NOEXCEPT { return size_; }

    /** @brief Returns true when no field is stored. */
    bool empty() CASTLE_CONST CASTLE_NOEXCEPT { return size_ == 0U; }

    /** @brief Returns true when every slot is used. */
    bool full() CASTLE_CONST CASTLE_NOEXCEPT { return size_ == MaxHeaders; }

    /**
     * @brief Appends a field without replacing an existing one.
     *
     * @return `ok`, `invalid_argument` for invalid syntax, `full` when no slot is left, or `out_of_range` when a text exceeds its capacity.
     */
    castle::status add(string_view name, string_view value) CASTLE_NOEXCEPT
    {
        if (!valid_name(name) || !valid_value(value))
        {
            return castle::status::invalid_argument;
        }
        if (size_ == MaxHeaders)
        {
            return castle::status::full;
        }
        if (name.size() > MaxNameSize || value.size() > MaxValueSize)
        {
            return castle::status::out_of_range;
        }
        copy(fields_[size_], name, value);
        ++size_;
        return castle::status::ok;
    }

    /**
     * @brief Replaces the first field named `name` (case-insensitive), or appends it when absent.
     *
     * @return Same results as `add()`.
     */
    castle::status set(string_view name, string_view value) CASTLE_NOEXCEPT
    {
        if (!valid_name(name) || !valid_value(value))
        {
            return castle::status::invalid_argument;
        }
        if (name.size() > MaxNameSize || value.size() > MaxValueSize)
        {
            return castle::status::out_of_range;
        }
        for (size_type i = 0U; i < size_; ++i)
        {
            if (ascii_iequal(view_name(fields_[i]), name))
            {
                copy(fields_[i], name, value);
                return castle::status::ok;
            }
        }
        return add(name, value);
    }

    /** @brief Removes the first field named `name`; returns true when one was removed. */
    bool remove(string_view name) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < size_; ++i)
        {
            if (ascii_iequal(view_name(fields_[i]), name))
            {
                for (size_type j = i + 1U; j < size_; ++j)
                {
                    fields_[j - 1U] = fields_[j];
                }
                --size_;
                return true;
            }
        }
        return false;
    }

    /** @brief Returns the field at `index`, or an empty field when out of range. */
    header_view operator[](size_type index) CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (index >= size_)
        {
            return header_view{};
        }
        return header_view{view_name(fields_[index]), view_value(fields_[index])};
    }

    /** @brief Returns the value of the first field named `name`, or an empty view when absent. */
    string_view get(string_view name) CASTLE_CONST CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < size_; ++i)
        {
            if (ascii_iequal(view_name(fields_[i]), name))
            {
                return view_value(fields_[i]);
            }
        }
        return string_view();
    }

    /** @brief Returns true when a field named `name` exists. */
    bool contains(string_view name) CASTLE_CONST CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < size_; ++i)
        {
            if (ascii_iequal(view_name(fields_[i]), name))
            {
                return true;
            }
        }
        return false;
    }

private:
    /** @brief Accepts an RFC 9110 token, optionally prefixed by `:` for an HTTP/2 pseudo-header. */
    static bool valid_name(string_view name) CASTLE_NOEXCEPT
    {
        if (name.empty())
        {
            return false;
        }
        size_type first = 0U;
        if (name[0U] == ':')
        {
            if (name.size() == 1U)
            {
                return false;
            }
            first = 1U; // HTTP/2 pseudo-header field.
        }
        for (size_type i = first; i < name.size(); ++i)
        {
            if (!detail::token_char(name[i]))
            {
                return false;
            }
        }
        return true;
    }

    /** @brief Rejects NUL, CR, LF and other control characters; horizontal tab is allowed. */
    static bool valid_value(string_view value) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < value.size(); ++i)
        {
            unsigned char c = static_cast<unsigned char>(value[i]);
            if (c == 0U || c == '\r' || c == '\n' || (c < 32U && c != '\t') || c == 127U)
            {
                return false;
            }
        }
        return true;
    }

    /** @brief Stores `name` and `value` NUL-terminated; the caller has already checked capacity. */
    static void copy(field& out, string_view name, string_view value) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < name.size(); ++i)
        {
            out.name[i] = name[i];
        }
        out.name[name.size()] = '\0';
        for (size_type i = 0U; i < value.size(); ++i)
        {
            out.value[i] = value[i];
        }
        out.value[value.size()] = '\0';
        out.name_size = name.size();
        out.value_size = value.size();
    }

    /** @brief Returns the stored name of `value`. */
    static string_view view_name(field CASTLE_CONST& value) CASTLE_NOEXCEPT
    {
        return string_view(value.name, value.name_size);
    }

    /** @brief Returns the stored value of `value`. */
    static string_view view_value(field CASTLE_CONST& value) CASTLE_NOEXCEPT
    {
        return string_view(value.value, value.value_size);
    }

    field fields_[MaxHeaders]{};
    size_type size_ = 0U;
};

template <size_type MaxHeaders = 16U,
          size_type MaxNameSize = 64U,
          size_type MaxValueSize = 256U>
using headers = basic_headers<MaxHeaders, MaxNameSize, MaxValueSize>;

} // namespace http
} // namespace protocols
} // namespace castle

#endif // CASTLE_EXT_PROTOCOLS_HTTP_HEADERS_HPP
