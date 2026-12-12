#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>

namespace {

std::optional<std::string> read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

} // namespace

int main() {
    // The installed tooling library: a PNG round trip of one pixel.
    kumihimo::CapturedImage image;
    image.extent = {1, 1};
    image.pixels = {12, 34, 56, 255};
    const auto png = kumihimo::encode_png(image);
    if (!png) return 1;
    const auto decoded = kumihimo::decode_png(*png.value);
    if (!decoded || *decoded.value != image) return 2;
    // The view and its import as kumihimo_add_documents checked and wrote them into the build.
    const std::filesystem::path documents = KUMIHIMO_CONSUMER_DOCUMENTS;
    const auto source = read(documents / "views/consumer.kumihimo");
    if (!source) return 3;
    const kumihimo::authoring::ViewSources sources = [&](std::string_view file) {
        return read(documents / std::filesystem::path(std::string(file)));
    };
    const auto loaded = kumihimo::authoring::LoadedView::parse(*source, "views/consumer.kumihimo", sources);
    if (!loaded || loaded.value->files().size() != 2) return 4;
    std::cout << "Installed tools consumer: PNG round trip, checked documents loaded.\n";
    return 0;
}
