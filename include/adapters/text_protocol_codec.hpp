#ifndef ADAPTERS_TEXT_PROTOCOL_HPP
#define ADAPTERS_TEXT_PROTOCOL_HPP

#include <string>
#include <string_view>

namespace ai_coord::adapters::text_proto {

inline std::string escape_field(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const char ch : input) {
        switch (ch) {
            case '\\': out.append("\\\\"); break;
            case '\n': out.append("\\n");  break;
            case '\r': out.append("\\r");  break;
            case '|':  out.append("\\p");  break;
            default:   out.push_back(ch);  break;
        }
    }
    return out;
}

inline std::string unescape_field(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\\' && (i + 1U) < input.size()) {
            const char next = input[++i];
            switch (next) {
                case '\\': out.push_back('\\'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 'p':  out.push_back('|');  break;
                default:
                    out.push_back('\\');
                    out.push_back(next);
                    break;
            }
        } else {
            out.push_back(input[i]);
        }
    }
    return out;
}

} // namespace ai_coord::adapters::text_proto

#endif // ADAPTERS_TEXT_PROTOCOL_HPP