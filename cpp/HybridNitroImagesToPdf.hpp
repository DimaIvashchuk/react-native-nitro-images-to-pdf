#pragma once

#include "HybridImagesToPdfSpec.hpp"

namespace margelo::nitro::nitroimagestopdf {
class HybridNitroImagesToPdf: public HybridImagesToPdfSpec {
public:
    HybridNitroImagesToPdf(): HybridObject(TAG) {}
public:
    std::shared_ptr<Promise<void>> createPdf(const CreatePdfOptions& options) override;
};
}
