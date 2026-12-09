#pragma once

#include "lab_core.h"

#include <algorithm>
#include <array>

namespace shader_lab {
  struct Vertex {
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DWORD color;
    DirectX::XMFLOAT2 uv;
  };

  struct TreeGeometry {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
  };

  struct TreeDecoration {
    DirectX::XMFLOAT3 position;
    float scale;
  };

  struct DetailedTree {
    TreeGeometry trunk;
    TreeGeometry branches;
    TreeGeometry needles;
    TreeGeometry cards;
    TreeGeometry cable;
    TreeGeometry star;
    std::vector<TreeDecoration> ornaments;
    std::vector<TreeDecoration> bulbs;
    std::vector<DirectX::XMFLOAT3> wireSupports;
    uint32_t needleCount = 0;
  };

  class TreeBuilder {
  public:
    DetailedTree build() {
      using namespace DirectX;
      std::vector<XMFLOAT3> trunk;
      for (int i = 0; i <= 24; ++i) {
        float t = i / 24.f;
        trunk.push_back({ 0.02f * std::sin(t * 7), t * 4.9f, 0.015f * std::sin(t * 9) });
      }
      tube(m_tree.trunk, trunk, 0.155f, 0.018f, 14, 0xffb8a696);
      for (int tier = 0; tier < 12; ++tier) {
        std::vector<XMFLOAT3> supports;
        int count = 8 + tier % 3;
        float height = 0.65f + tier * 0.34f;
        for (int branch = 0; branch < count; ++branch) {
          float angle = branch * 2 * kPi / count + tier * 2.399963f + random() * 0.16f;
          float length = radius(height) * (0.92f + random() * 0.16f);
          std::vector<XMFLOAT3> limb;
          for (int i = 0; i <= 12; ++i) {
            float t = i / 12.f;
            float a = angle + 0.09f * std::sin(t * 3);
            limb.push_back({ std::cos(a) * (0.06f + length * t),
              height - 0.15f * std::sin(t * kPi) + t * 0.13f, std::sin(a) * (0.06f + length * t) });
          }
          tube(m_tree.branches, limb, 0.026f * (1 - tier / 18.f), 0.002f, 6, 0xff918374);
          if (tier % 2) { supports.push_back(limb[9 + branch % 3]); }
          populateNeedles(limb, 3);
          for (int twig = 2; twig <= 11; ++twig) {
            for (int side : { -1, 1 }) {
              float t = twig / 12.f;
              XMFLOAT3 start = limb[twig];
              float reach = (0.25f + 0.22f * (1 - t)) * (0.55f + length * 0.3f);
              float direction = angle + side * (0.65f + 0.35f * t);
              std::vector<XMFLOAT3> shoot;
              for (int j = 0; j <= 5; ++j) {
                float f = j / 5.f;
                shoot.push_back({ start.x + std::cos(direction) * reach * f,
                  start.y + 0.08f * f + 0.04f * f * f, start.z + std::sin(direction) * reach * f });
              }
              tube(m_tree.branches, shoot, 0.0045f, 0.0008f, 4, 0xffa29b74);
              populateNeedles(shoot, 2);
              cards(shoot.front(), shoot.back(), reach * 0.46f);
            }
          }
        }
        if (tier % 4 == 3) { std::reverse(supports.begin(), supports.end()); }
        m_tree.wireSupports.insert(m_tree.wireSupports.end(), supports.begin(), supports.end());
      }
      for (int i = 0; i < 18; ++i) {
        float y = 4.35f + i * 0.032f;
        float angle = i * 2.399963f;
        float reach = (4.98f - y) * 0.48f;
        std::vector<XMFLOAT3> shoot;
        for (int j = 0; j <= 5; ++j) {
          float t = j / 5.f;
          shoot.push_back({ std::cos(angle) * reach * t,y + t * 0.08f,std::sin(angle) * reach * t });
        }
        tube(m_tree.branches, shoot, 0.004f, 0.001f, 4, 0xffa29b74);
        populateNeedles(shoot, 3);
        cards(shoot.front(), shoot.back(), 0.065f);
      }
      for (size_t span = 1; span < m_tree.wireSupports.size(); ++span) {
        XMVECTOR a = XMLoadFloat3(&m_tree.wireSupports[span - 1]);
        XMVECTOR b = XMLoadFloat3(&m_tree.wireSupports[span]);
        float length = XMVectorGetX(XMVector3Length(b - a));
        float sag = std::min(0.20f, length * 0.18f);
        std::vector<XMFLOAT3> cable;
        for (int i = 0; i <= 12; ++i) {
          float t = i / 12.f;
          cable.push_back(store(XMVectorLerp(a, b, t) - XMVectorSet(0, 4 * sag * t * (1 - t), 0, 0)));
        }
        tube(m_tree.cable, cable, 0.007f, 0.007f, 5, 0xff384535);
        for (int sample : span % 2 ? std::vector<int> { 4,8 } : std::vector<int> { 6 }) {
          XMFLOAT3 socket = cable[sample];
          XMFLOAT3 bulb = socket;
          bulb.y -= 0.045f;
          tube(m_tree.cable, { socket,bulb }, 0.006f, 0.006f, 5, 0xff384535);
          m_tree.bulbs.push_back({ bulb,0.025f + random() * 0.012f });
        }
      }
      for (int i = 0; i < 42; ++i) {
        float y = 0.85f + (i % 7) * 0.49f + random() * 0.12f;
        float angle = i * 2.399963f;
        float r = radius(y) + 0.015f;
        m_tree.ornaments.push_back({ { std::cos(angle) * r, y - 0.05f, std::sin(angle) * r }, 0.105f + random() * 0.055f });
      }
      star();
      return std::move(m_tree);
    }

    static float radius(float height) {
      return 2.15f * std::pow(std::max(0.02f, 1 - height / 5.05f), 0.85f);
    }

  private:
    DetailedTree m_tree;
    uint32_t m_seed = 0x43a71f29;

    float random() {
      m_seed = m_seed * 1664525u + 1013904223u;
      return (m_seed >> 8) / 16777216.f;
    }

    static DirectX::XMFLOAT3 store(DirectX::FXMVECTOR v) {
      DirectX::XMFLOAT3 result;
      DirectX::XMStoreFloat3(&result, v);
      return result;
    }

    static void basis(DirectX::FXMVECTOR direction, DirectX::XMVECTOR& u, DirectX::XMVECTOR& v) {
      using namespace DirectX;
      XMVECTOR up = std::abs(XMVectorGetY(direction)) > 0.95f ? XMVectorSet(1, 0, 0, 0) : XMVectorSet(0, 1, 0, 0);
      u = XMVector3Normalize(XMVector3Cross(direction, up));
      v = XMVector3Normalize(XMVector3Cross(direction, u));
    }

    static void tube(TreeGeometry& mesh, const std::vector<DirectX::XMFLOAT3>& points,
        float startRadius, float endRadius, int sides, DWORD color) {
      using namespace DirectX;
      uint32_t first = uint32_t(mesh.vertices.size());
      for (size_t i = 0; i < points.size(); ++i) {
        XMVECTOR center = XMLoadFloat3(&points[i]);
        XMVECTOR direction = i + 1 < points.size() ? XMLoadFloat3(&points[i + 1]) - center : center - XMLoadFloat3(&points[i - 1]);
        direction = XMVector3Normalize(direction);
        XMVECTOR u, v;
        basis(direction, u, v);
        float t = float(i) / float(points.size() - 1);
        float radius = startRadius + (endRadius - startRadius) * t;
        for (int side = 0; side <= sides; ++side) {
          float angle = side * 2 * kPi / sides;
          XMVECTOR normal = u * std::cos(angle) + v * std::sin(angle);
          mesh.vertices.push_back({ store(center + normal * radius), store(normal), color, { side / float(sides), t * 4 } });
          if (i + 1 < points.size() && side < sides) {
            uint32_t a = first + uint32_t(i) * (sides + 1) + side;
            uint32_t b = a + sides + 1;
            mesh.indices.insert(mesh.indices.end(), { a,a + 1,b,a + 1,b + 1,b });
          }
        }
      }
    }

    void needle(DirectX::FXMVECTOR root, DirectX::FXMVECTOR direction, float length) {
      using namespace DirectX;
      auto& mesh = m_tree.needles;
      uint32_t first = uint32_t(mesh.vertices.size());
      XMVECTOR u, v;
      basis(direction, u, v);
      float brightness = 0.65f + random() * 0.55f;
      DWORD color = D3DCOLOR_XRGB(int(42 * brightness), int(100 * brightness), int(53 * brightness));
      for (int side = 0; side < 3; ++side) {
        float angle = side * 2 * kPi / 3;
        XMVECTOR normal = u * std::cos(angle) + v * std::sin(angle);
        mesh.vertices.push_back({ store(root + normal * 0.006f), store(normal), color, { 0.5f,0 } });
      }
      mesh.vertices.push_back({ store(root + direction * length), store(direction),
        D3DCOLOR_XRGB(int(62 * brightness), int(135 * brightness), int(68 * brightness)), { 0.5f,1 } });
      mesh.indices.insert(mesh.indices.end(), { first,first + 1,first + 3,first + 1,first + 2,first + 3,first + 2,first,first + 3 });
      ++m_tree.needleCount;
    }

    void populateNeedles(const std::vector<DirectX::XMFLOAT3>& points, int density) {
      using namespace DirectX;
      for (size_t i = 0; i + 1 < points.size(); ++i) {
        XMVECTOR start = XMLoadFloat3(&points[i]);
        XMVECTOR end = XMLoadFloat3(&points[i + 1]);
        XMVECTOR direction = XMVector3Normalize(end - start);
        XMVECTOR u, v;
        basis(direction, u, v);
        for (int j = 0; j < density; ++j) {
          XMVECTOR root = XMVectorLerp(start, end, (j + random()) / density);
          for (int side = 0; side < 5; ++side) {
            float angle = side * 2 * kPi / 5 + random() * 0.45f;
            XMVECTOR needleDirection = XMVector3Normalize(u * std::cos(angle) + v * std::sin(angle) + direction * 0.65f);
            needle(root, needleDirection, 0.055f + random() * 0.065f);
          }
        }
      }
    }

    void cards(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, float width) {
      using namespace DirectX;
      XMVECTOR start = XMLoadFloat3(&a), end = XMLoadFloat3(&b);
      XMVECTOR direction = XMVector3Normalize(end - start);
      XMVECTOR u, v;
      basis(direction, u, v);
      auto& mesh = m_tree.cards;
      for (int plane = 0; plane < 3; ++plane) {
        float angle = plane * kPi / 3;
        XMVECTOR side = (u * std::cos(angle) + v * std::sin(angle)) * width;
        XMFLOAT3 normal = store(XMVector3Normalize(XMVector3Cross(direction, side)));
        uint32_t first = uint32_t(mesh.vertices.size());
        mesh.vertices.push_back({ store(start - side), normal, 0xffffffff, { 0,0 } });
        mesh.vertices.push_back({ store(end - side), normal, 0xffffffff, { 1,0 } });
        mesh.vertices.push_back({ store(end + side), normal, 0xffffffff, { 1,1 } });
        mesh.vertices.push_back({ store(start + side), normal, 0xffffffff, { 0,1 } });
        mesh.indices.insert(mesh.indices.end(), { first,first + 1,first + 2,first,first + 2,first + 3 });
      }
    }

    void star() {
      using namespace DirectX;
      auto& mesh = m_tree.star;
      std::array<XMFLOAT3, 10> outline;
      for (int i = 0; i < 10; ++i) {
        float angle = kPi / 2 + i * kPi / 5;
        float r = i % 2 ? 0.135f : 0.30f;
        outline[i] = { std::cos(angle) * r, 5.12f + std::sin(angle) * r, 0 };
      }
      for (int face : { -1, 1 }) {
        for (int i = 0; i < 10; ++i) {
          XMFLOAT3 center { 0,5.12f,face * 0.085f };
          XMVECTOR a = XMLoadFloat3(&outline[i]), b = XMLoadFloat3(&outline[(i + 1) % 10]);
          XMFLOAT3 normal = store(XMVector3Normalize(XMVector3Cross(a - XMLoadFloat3(&center), b - XMLoadFloat3(&center))));
          if (face < 0) { normal = { -normal.x,-normal.y,-normal.z }; }
          uint32_t first = uint32_t(mesh.vertices.size());
          mesh.vertices.push_back({ center, normal, 0xffffffff, { 0.5f,0.5f } });
          mesh.vertices.push_back({ outline[i], normal, 0xffffffff, { 0,0 } });
          mesh.vertices.push_back({ outline[(i + 1) % 10], normal, 0xffffffff, { 1,1 } });
          if (face > 0) { mesh.indices.insert(mesh.indices.end(), { first,first + 1,first + 2 }); }
          else { mesh.indices.insert(mesh.indices.end(), { first,first + 2,first + 1 }); }
        }
      }
    }
  };
}
