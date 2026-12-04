#pragma once

#include <cstddef>
#include <memory>
#include <string>

namespace qdnx {

class OfficeDocument;

struct OfficeRequest {
    std::shared_ptr<OfficeDocument> document;
    std::size_t section = 0;
};

struct OfficePageInfo {
    OfficeRequest request;
    std::size_t count = 0;
    std::string title;
};

}
