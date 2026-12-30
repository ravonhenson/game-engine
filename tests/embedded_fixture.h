#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

// One mesh with two primitives sharing a color map and packed linear data.
// The same image is supplied as a path, a data URI, or a GLB buffer view.
namespace fixture {
namespace fs = std::filesystem;
inline void write(const fs::path& root) {
    fs::create_directories(root);
    fs::copy_file(ASSET_DIR "battlefield/coral.png", root / "color.png",
                  fs::copy_options::overwrite_existing);
    std::ifstream input(root / "color.png", std::ios::binary);
    std::string png((std::istreambuf_iterator<char>(input)), {});
    const float vertices[] = {-1, -1, 0, 0, 0, 1, 0, 0, 1, -1, 0,   0,
                              0,  1,  1, 0, 0, 1, 0, 0, 0, 1,  .5f, 1};
    const std::string geometry(reinterpret_cast<const char*>(vertices), sizeof(vertices));
    const std::string primitive =
        R"({"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"material":0})";
    auto model = [&](std::string image, bool binary) {
        std::string buffer =
            binary ? R"({"byteLength":)" + std::to_string(geometry.size() + png.size()) + "}"
                   : R"({"byteLength":96,"uri":"tri.bin"})";
        std::string view = binary ? R"(,{"buffer":0,"byteOffset":96,"byteLength":)" +
                                        std::to_string(png.size()) + "}"
                                  : "";
        return R"({"asset":{"version":"2.0"},"buffers":[)" + buffer + R"(],
          "bufferViews":[{"buffer":0,"byteLength":96,"byteStride":32,"target":34962})" +
               view + R"(],
          "accessors":[
          {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
          {"bufferView":0,"byteOffset":12,"componentType":5126,"count":3,"type":"VEC3"},
          {"bufferView":0,"byteOffset":24,"componentType":5126,"count":3,"type":"VEC2"}],
          "images":[)" +
               image + R"(],"textures":[{"source":0}],
          "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":0}},
          "occlusionTexture":{"index":0}}],
          "meshes":[{"primitives":[)" +
               primitive + "," + primitive +
               R"(]}],"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
    };
    std::ofstream(root / "tri.bin", std::ios::binary) << geometry;
    std::ofstream(root / "external.gltf") << model(R"({"uri":"color.png"})", false);
    // The default scene is the second. Its left and right nodes instance a
    // single mesh, while another mesh deliberately lacks normals and UVs.
    auto assembly = model(R"({"uri":"color.png"})", false);
    assembly.resize(assembly.find(R"("meshes":)"));
    assembly += R"("meshes":[
        {"name":"Flag","primitives":[)" +
                primitive + R"(]},
        {"name":"Plate","primitives":[{"attributes":{"POSITION":0}}]},
        {"name":"Unused","primitives":[{"attributes":{"POSITION":0},"mode":0}]}],
        "nodes":[
        {"name":"Frame","translation":[0,0,-5],"scale":[2,1,1],"children":[1,2,3]},
        {"name":"Left","mesh":0,"translation":[-0.8,0,0],"scale":[0.3,0.5,1]},
        {"name":"Right","mesh":0,"matrix":[-0.3,0,0,0, 0,0.5,0,0, 0,0,1,0, 0.8,0,0,1]},
        {"name":"Joint","rotation":[0,0,0.70710678,0.70710678],"children":[4]},
        {"mesh":1,"scale":[0.5,0.3,1]},
        {"mesh":2}],
        "scenes":[{"nodes":[5]},{"name":"Assembly","nodes":[0]}],"scene":1})";
    std::ofstream(root / "assembly.gltf") << assembly;
    auto variant = [&](const char* file, std::string from, std::string to) {
        auto copy = assembly;
        copy.replace(copy.find(from), from.size(), to);
        std::ofstream(root / file) << copy;
    };
    auto withCamera = assembly;
    withCamera.insert(
        withCamera.find(R"("nodes":)"),
        R"("cameras":[{"type":"perspective","perspective":{"yfov":1.0,"znear":0.125,"zfar":80}}],)");
    withCamera.insert(withCamera.find(R"("name":"Left")"),
                      R"("camera":0,"extensions":{"KHR_lights_punctual":{"light":0}},)");
    withCamera.insert(withCamera.find(R"("name":"Right")"),
                      R"("extensions":{"KHR_lights_punctual":{"light":1}},)");
    withCamera.insert(
        1,
        R"("extensionsUsed":["KHR_lights_punctual"],"extensionsRequired":["KHR_lights_punctual"],"extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","color":[0.5,1,0],"intensity":8,"range":5},{"type":"spot","intensity":6,"spot":{"innerConeAngle":0.2,"outerConeAngle":0.4}}]}},)");
    std::ofstream(root / "camera.gltf") << withCamera;
    variant("points.gltf", R"("scene":1)", R"("scene":0)");
    variant("late-texture.gltf", R"("children":[1,2,3])", R"("children":[3,1,2])");
    variant("missing.gltf", "tri.bin", "unavailable.bin");
    variant("short.gltf", "tri.bin", "data:application/octet-stream;base64,AAAA");
    variant("required.gltf", R"("scene":1)",
            R"("scene":1,"extensionsRequired":["KHR_materials_volume"])");
    variant("matrix-trs.gltf", R"("matrix":[)", R"("translation":[0,0,0],"matrix":[)");
    variant("singular.gltf", "[2,1,1]", "[2,0,1]");
    variant("broken-map.gltf", "color.png", "lost.png");
    variant("uv.gltf", R"(,"TEXCOORD_0":2)", "");
    variant("alpha.gltf", R"("pbrMetallicRoughness")",
            R"("alphaMode":"BLEND","pbrMetallicRoughness")");
    // The triangle normals are also valid linear blue vertex colors.
    auto colors = model(R"({"uri":"color.png"})", false);
    colors.resize(colors.find(R"("materials":)"));
    colors += R"("extensionsRequired":["KHR_materials_unlit","KHR_materials_emissive_strength"],
        "extensionsUsed":["KHR_materials_unlit","KHR_materials_emissive_strength"],
        "materials":[
          {"name":"Paint","extensions":{"KHR_materials_unlit":{}}},
          {"name":"Glow","emissiveFactor":[1,0,0],"emissiveTexture":{"index":0},
           "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":2}}}],
        "meshes":[
          {"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"COLOR_0":1},"material":0}]},
          {"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"material":1}]}],
        "nodes":[{"mesh":0,"translation":[-1.25,0,-4]}, {"mesh":1,"translation":[1.25,0,-4]}],
        "scenes":[{"nodes":[0,1]}],"scene":0})";
    std::ofstream(root / "colors.gltf") << colors;
    // Base64 of assets/battlefield/coral.png.
    std::ofstream(root / "inline.gltf") << model(
        R"({"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAkAAAABCAIAAACDoBMqAAAAJUlEQVR4nGNYcuzxk8//VdQc7TUt/q9T///l1G0T9QYZ6/+pDgDd2w6RmAn0kQAAAABJRU5ErkJggg=="})",
        false);
    // Solid coral 2x2 JPEG for the second decoder path.
    std::ofstream(root / "jpeg.gltf") << model(
        R"({"uri":"data:image/jpeg;base64,)"
        "/9j/4AAQSkZJRgABAQEAYABgAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC"
        "4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/2wBDAQkJCQwLDBgNDRgyIRwhMjIyMjIyMjIyMjIyMjIy"
        "MjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjL/wAARCAACAAIDASIAAhEBAxEB/8QAHwAAAQ"
        "UBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1Fh"
        "ByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZW"
        "ZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW"
        "19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtR"
        "EAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcY"
        "GRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJ"
        "maoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMB"
        "AAIRAxEAPwDoKKKK+XPvD//Z"
        R"("})",
        false);
    std::ofstream(root / "invalid.gltf") << model(R"({"uri":"data:image/png;base64,!!!!"})", false);
    std::ofstream(root / "corrupt.gltf") << model(R"({"uri":"data:image/png;base64,AAAA"})", false);
    auto json = model(R"({"bufferView":1,"mimeType":"image/png"})", true);
    auto bin  = geometry + png;
    while (json.size() % 4)
        json += ' ';
    while (bin.size() % 4)
        bin += '\0';
    std::ofstream glb(root / "packed.glb", std::ios::binary);
    auto word = [&](uint32_t value) {
        for (int i = 0; i < 4; ++i)
            glb.put(char(value >> (i * 8)));
    };
    glb << "glTF";
    word(2);
    word(uint32_t(28 + json.size() + bin.size()));
    word(uint32_t(json.size()));
    glb << "JSON" << json;
    word(uint32_t(bin.size()));
    glb.write("BIN\0", 4) << bin;
}
}  // namespace fixture
