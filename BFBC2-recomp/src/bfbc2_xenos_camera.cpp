// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_xenos_camera.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace bfbc2 {
namespace {

using Matrix4 = std::array<float, 16>;

constexpr uint32_t kViewProjectionConstant = 188;
constexpr uint32_t kCameraToWorldConstant = 192;

Matrix4 LoadMatrix(std::span<const uint32_t> constants,
                   uint32_t first_constant) {
  Matrix4 result{};
  for (size_t component = 0; component < result.size(); ++component) {
    result[component] =
        std::bit_cast<float>(constants[first_constant * 4 + component]);
  }
  return result;
}

Matrix4 Multiply(const Matrix4 &left, const Matrix4 &right) {
  Matrix4 result{};
  for (size_t row = 0; row < 4; ++row) {
    for (size_t column = 0; column < 4; ++column) {
      for (size_t inner = 0; inner < 4; ++inner) {
        result[row * 4 + column] +=
            left[row * 4 + inner] * right[inner * 4 + column];
      }
    }
  }
  return result;
}

Matrix4 Transpose(const Matrix4 &value) {
  Matrix4 result{};
  for (size_t row = 0; row < 4; ++row) {
    for (size_t column = 0; column < 4; ++column) {
      result[row * 4 + column] = value[column * 4 + row];
    }
  }
  return result;
}

float Length3(const Matrix4 &value, size_t row) {
  const size_t offset = row * 4;
  return std::sqrt(value[offset] * value[offset] +
                   value[offset + 1] * value[offset + 1] +
                   value[offset + 2] * value[offset + 2]);
}

float Dot3(const Matrix4 &value, size_t left_row, size_t right_row) {
  const size_t left = left_row * 4;
  const size_t right = right_row * 4;
  return value[left] * value[right] +
         value[left + 1] * value[right + 1] +
         value[left + 2] * value[right + 2];
}

bool IsFiniteMatrix(const Matrix4 &value) {
  return std::all_of(value.begin(), value.end(), [](float component) {
    return std::isfinite(component) && std::abs(component) < 1.0e8f;
  });
}

bool IsOrthonormalAffine(const Matrix4 &value) {
  constexpr float kLengthTolerance = 0.2f;
  constexpr float kDotTolerance = 0.2f;
  for (size_t row = 0; row < 3; ++row) {
    if (std::abs(Length3(value, row) - 1.0f) > kLengthTolerance) {
      return false;
    }
  }
  return std::abs(Dot3(value, 0, 1)) < kDotTolerance &&
         std::abs(Dot3(value, 0, 2)) < kDotTolerance &&
         std::abs(Dot3(value, 1, 2)) < kDotTolerance &&
         std::abs(value[3]) < 0.01f && std::abs(value[7]) < 0.01f &&
         std::abs(value[11]) < 0.01f &&
         std::abs(value[15] - 1.0f) < 0.01f;
}

bool HasFullRank(Matrix4 value) {
  float scale = 0.0f;
  for (float component : value) {
    scale = std::max(scale, std::abs(component));
  }
  if (scale < 1.0e-6f) {
    return false;
  }
  const float minimum_pivot = scale * 1.0e-6f;
  for (size_t column = 0; column < 4; ++column) {
    size_t pivot_row = column;
    for (size_t row = column + 1; row < 4; ++row) {
      if (std::abs(value[row * 4 + column]) >
          std::abs(value[pivot_row * 4 + column])) {
        pivot_row = row;
      }
    }
    if (std::abs(value[pivot_row * 4 + column]) < minimum_pivot) {
      return false;
    }
    for (size_t entry = 0; entry < 4; ++entry) {
      std::swap(value[column * 4 + entry],
                value[pivot_row * 4 + entry]);
    }
    const float pivot = value[column * 4 + column];
    for (size_t row = column + 1; row < 4; ++row) {
      const float factor = value[row * 4 + column] / pivot;
      for (size_t entry = column; entry < 4; ++entry) {
        value[row * 4 + entry] -=
            factor * value[column * 4 + entry];
      }
    }
  }
  return true;
}

Matrix4 InvertOrthonormalAffine(const Matrix4 &value) {
  Matrix4 result{};
  result[0] = value[0];
  result[1] = value[4];
  result[2] = value[8];
  result[4] = value[1];
  result[5] = value[5];
  result[6] = value[9];
  result[8] = value[2];
  result[9] = value[6];
  result[10] = value[10];
  result[15] = 1.0f;
  for (size_t column = 0; column < 3; ++column) {
    result[12 + column] =
        -(value[12] * result[column] +
          value[13] * result[4 + column] +
          value[14] * result[8 + column]);
  }
  return result;
}

// Inverts [A t; 0 1] for matrices applied to column vectors.
std::optional<Matrix4> InvertAffineColumns(const Matrix4 &value) {
  const float a = value[0], b = value[1], c = value[2];
  const float d = value[4], e = value[5], f = value[6];
  const float g = value[8], h = value[9], i = value[10];
  const float cofactor0 = e * i - f * h;
  const float cofactor1 = f * g - d * i;
  const float cofactor2 = d * h - e * g;
  const float determinant = a * cofactor0 + b * cofactor1 + c * cofactor2;
  if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-6f) {
    return std::nullopt;
  }
  const float inverse_determinant = 1.0f / determinant;
  Matrix4 result{};
  result[0] = cofactor0 * inverse_determinant;
  result[1] = (c * h - b * i) * inverse_determinant;
  result[2] = (b * f - c * e) * inverse_determinant;
  result[4] = cofactor1 * inverse_determinant;
  result[5] = (a * i - c * g) * inverse_determinant;
  result[6] = (c * d - a * f) * inverse_determinant;
  result[8] = cofactor2 * inverse_determinant;
  result[9] = (b * g - a * h) * inverse_determinant;
  result[10] = (a * e - b * d) * inverse_determinant;
  for (size_t row = 0; row < 3; ++row) {
    result[row * 4 + 3] = -(result[row * 4] * value[3] +
                            result[row * 4 + 1] * value[7] +
                            result[row * 4 + 2] * value[11]);
  }
  result[15] = 1.0f;
  return result;
}

bool HasAffineLastRow(const Matrix4 &value) {
  return std::abs(value[12]) < 1.0e-4f && std::abs(value[13]) < 1.0e-4f &&
         std::abs(value[14]) < 1.0e-4f &&
         std::abs(value[15] - 1.0f) < 1.0e-4f;
}

std::optional<std::array<float, 3>> LoadEye(std::span<const uint32_t> constants,
                                            uint32_t constant) {
  std::array<float, 3> eye{};
  for (size_t component = 0; component < eye.size(); ++component) {
    eye[component] =
        std::bit_cast<float>(constants[constant * 4 + component]);
    if (!std::isfinite(eye[component]) || std::abs(eye[component]) >= 1.0e8f) {
      return std::nullopt;
    }
  }
  return eye;
}

// Builds the native camera from a guest world-to-view matrix (rows applied to
// column vectors) and the guest's x/y projection scales.
XenosCameraCandidate MakeNativeCamera(const Matrix4 &view, float x_scale,
                                      float y_scale,
                                      const std::array<float, 3> &guest_eye) {
  XenosCameraCandidate result;
  result.guest_eye = guest_eye;
  result.camera.view = Transpose(view);
  result.camera_to_world = InvertOrthonormalAffine(result.camera.view);
  result.camera.projection = {
      x_scale, 0.0f, 0.0f, 0.0f,
      0.0f, y_scale, 0.0f, 0.0f,
      0.0f, 0.0f, -1.0f, -1.0f,
      0.0f, 0.0f, -kNativeCameraNear, 0.0f,
  };
  result.camera.view_projection =
      Multiply(result.camera.view, result.camera.projection);
  return result;
}

// Splits a world-to-clip matrix (rows applied to column vectors) into a
// right-handed rigid view and an on-axis perspective whose clip w is -view z,
// then requires the view's eye to equal the eye constant. Object-to-clip
// matrices of translated objects also split cleanly, but their eye is
// relative to the object and never matches.
std::optional<XenosCameraCandidate>
DecodeViewProjectionWithEye(std::span<const uint32_t> constants,
                            uint32_t view_projection_constant,
                            uint32_t eye_constant) {
  const Matrix4 clip = LoadMatrix(constants, view_projection_constant);
  const auto eye = LoadEye(constants, eye_constant);
  if (!IsFiniteMatrix(clip) || !eye) {
    return std::nullopt;
  }
  // Unused constants are zero, so a zero eye verifies nothing: camera-relative
  // world-to-clip matrices have no translation and would match it.
  if ((*eye)[0] == 0.0f && (*eye)[1] == 0.0f && (*eye)[2] == 0.0f) {
    return std::nullopt;
  }
  constexpr float kTolerance = 1.0e-3f;
  const float x_scale = Length3(clip, 0);
  const float y_scale = Length3(clip, 1);
  if (!(x_scale > 1.0e-3f) || !(y_scale > 1.0e-3f) ||
      std::abs(Length3(clip, 3) - 1.0f) > kTolerance) {
    return std::nullopt;
  }
  Matrix4 view{};
  for (size_t column = 0; column < 4; ++column) {
    view[column] = clip[column] / x_scale;
    view[4 + column] = clip[4 + column] / y_scale;
    view[8 + column] = -clip[12 + column];
  }
  view[15] = 1.0f;
  for (size_t row = 0; row < 3; ++row) {
    if (std::abs(Length3(view, row) - 1.0f) > kTolerance) {
      return std::nullopt;
    }
  }
  if (std::abs(Dot3(view, 0, 1)) > kTolerance ||
      std::abs(Dot3(view, 0, 2)) > kTolerance ||
      std::abs(Dot3(view, 1, 2)) > kTolerance) {
    return std::nullopt;
  }
  // Right-handed: x cross y points along z.
  const float handedness =
      (view[1] * view[6] - view[2] * view[5]) * view[8] +
      (view[2] * view[4] - view[0] * view[6]) * view[9] +
      (view[0] * view[5] - view[1] * view[4]) * view[10];
  if (!(handedness > 0.0f)) {
    return std::nullopt;
  }
  // Clip z may mix in only view z and a constant.
  const float depth_scale = clip[8] * view[8] + clip[9] * view[9] +
                            clip[10] * view[10];
  const float depth_tolerance =
      kTolerance * std::max(1.0f, std::abs(depth_scale));
  for (size_t column = 0; column < 3; ++column) {
    if (std::abs(clip[8 + column] - depth_scale * view[8 + column]) >
        depth_tolerance) {
      return std::nullopt;
    }
  }

  // eye = -R^T t for view rows [R t].
  const float eye_scale = std::max(
      {1.0f, std::abs((*eye)[0]), std::abs((*eye)[1]), std::abs((*eye)[2])});
  for (size_t column = 0; column < 3; ++column) {
    const float derived = -(view[column] * view[3] +
                            view[4 + column] * view[7] +
                            view[8 + column] * view[11]);
    if (std::abs(derived - (*eye)[column]) > 1.0e-4f * eye_scale) {
      return std::nullopt;
    }
  }
  return MakeNativeCamera(view, x_scale, y_scale, *eye);
}

} // namespace

std::optional<XenosCameraCandidate>
DecodeXenosCameraConstants(std::span<const uint32_t> constants) {
  if (constants.size() < (kCameraToWorldConstant + 4) * 4) {
    return std::nullopt;
  }

  Matrix4 view_projection =
      LoadMatrix(constants, kViewProjectionConstant);
  Matrix4 camera_to_world =
      LoadMatrix(constants, kCameraToWorldConstant);
  if (!IsFiniteMatrix(view_projection) ||
      !IsFiniteMatrix(camera_to_world)) {
    return std::nullopt;
  }

  if (!IsOrthonormalAffine(camera_to_world)) {
    camera_to_world = Transpose(camera_to_world);
    view_projection = Transpose(view_projection);
  }
  if (!IsOrthonormalAffine(camera_to_world) ||
      !HasFullRank(view_projection)) {
    return std::nullopt;
  }

  XenosCameraCandidate result;
  result.camera_to_world = camera_to_world;
  result.camera.view = InvertOrthonormalAffine(camera_to_world);
  result.camera.view_projection = view_projection;
  result.camera.projection =
      Multiply(camera_to_world, view_projection);
  if (!IsFiniteMatrix(result.camera.projection) ||
      !HasFullRank(result.camera.projection)) {
    return std::nullopt;
  }
  return result;
}

std::optional<XenosCameraCandidate>
DecodeXenosObjectCameraConstants(std::span<const uint32_t> constants) {
  constexpr uint32_t kWorldConstant = 0;
  constexpr uint32_t kWorldClipConstant = 4;
  constexpr uint32_t kViewConstant = 8;
  constexpr uint32_t kEyeConstant = 12;
  if (constants.size() < (kEyeConstant + 1) * 4) {
    return std::nullopt;
  }

  // All three matrices are rows applied to column vectors.
  const Matrix4 world = LoadMatrix(constants, kWorldConstant);
  const Matrix4 world_clip = LoadMatrix(constants, kWorldClipConstant);
  const Matrix4 view = LoadMatrix(constants, kViewConstant);
  std::array<float, 3> eye{};
  for (size_t component = 0; component < eye.size(); ++component) {
    eye[component] =
        std::bit_cast<float>(constants[kEyeConstant * 4 + component]);
  }
  if (!IsFiniteMatrix(world) || !IsFiniteMatrix(world_clip) ||
      !IsFiniteMatrix(view) ||
      !std::all_of(eye.begin(), eye.end(), [](float component) {
        return std::isfinite(component) && std::abs(component) < 1.0e8f;
      })) {
    return std::nullopt;
  }
  if (!HasAffineLastRow(world)) {
    return std::nullopt;
  }
  const Matrix4 view_rows = Transpose(view);
  if (!IsOrthonormalAffine(view_rows)) {
    return std::nullopt;
  }
  const float eye_scale =
      std::max({1.0f, std::abs(eye[0]), std::abs(eye[1]), std::abs(eye[2])});
  for (size_t row = 0; row < 3; ++row) {
    const float view_space = view[row * 4] * eye[0] +
                             view[row * 4 + 1] * eye[1] +
                             view[row * 4 + 2] * eye[2] + view[row * 4 + 3];
    if (std::abs(view_space) > 1.0e-3f * eye_scale) {
      return std::nullopt;
    }
  }

  const auto world_inverse = InvertAffineColumns(world);
  if (!world_inverse) {
    return std::nullopt;
  }
  const Matrix4 camera_to_world = InvertOrthonormalAffine(view_rows);
  const Matrix4 guest_projection =
      Multiply(Multiply(world_clip, *world_inverse), Transpose(camera_to_world));
  if (!IsFiniteMatrix(guest_projection)) {
    return std::nullopt;
  }

  // Require a right-handed, on-axis perspective projection: clip x and y
  // depend only on view x and y, and clip w is -view z.
  const float x_scale = guest_projection[0];
  const float y_scale = guest_projection[5];
  if (!(x_scale > 1.0e-3f) || !(y_scale > 1.0e-3f)) {
    return std::nullopt;
  }
  const float tolerance = 1.0e-3f * std::max(x_scale, y_scale);
  if (std::abs(guest_projection[1]) > tolerance ||
      std::abs(guest_projection[2]) > tolerance ||
      std::abs(guest_projection[3]) > tolerance ||
      std::abs(guest_projection[4]) > tolerance ||
      std::abs(guest_projection[6]) > tolerance ||
      std::abs(guest_projection[7]) > tolerance ||
      std::abs(guest_projection[12]) > 1.0e-3f ||
      std::abs(guest_projection[13]) > 1.0e-3f ||
      std::abs(guest_projection[14] + 1.0f) > 1.0e-3f ||
      std::abs(guest_projection[15]) > 1.0e-3f) {
    return std::nullopt;
  }

  return MakeNativeCamera(view, x_scale, y_scale, eye);
}

std::optional<XenosCameraCandidate>
DecodeXenosViewProjectionCameraConstants(std::span<const uint32_t> constants) {
  constexpr uint32_t kFirstLayoutClip = 0;
  constexpr uint32_t kFirstLayoutEye = 4;
  constexpr uint32_t kSecondLayoutClip = 4;
  constexpr uint32_t kSecondLayoutEye = 9;
  if (constants.size() < (kSecondLayoutEye + 1) * 4) {
    return std::nullopt;
  }
  if (auto camera = DecodeViewProjectionWithEye(constants, kFirstLayoutClip,
                                                kFirstLayoutEye)) {
    return camera;
  }
  return DecodeViewProjectionWithEye(constants, kSecondLayoutClip,
                                     kSecondLayoutEye);
}

} // namespace bfbc2
