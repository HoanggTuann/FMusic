#include "CoverArt.h"

bool decodeCoverArt(int /*codecId*/, const uint8_t* /*data*/, size_t /*size*/, int /*maxSide*/,
                    std::vector<uint8_t>& /*rgba*/, int& /*outW*/, int& /*outH*/) {
    // Trên bản BASS, Windows/Android/iOS tự giải mã JPEG/PNG gốc qua QImage/BitmapFactory/UIImage.
    return false;
}
