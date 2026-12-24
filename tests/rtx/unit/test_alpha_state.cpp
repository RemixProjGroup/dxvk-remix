// Alpha test and blend state of a surface (deriveAlphaState), here for the category that ignores the alpha channel.

#include "../../test_utils.h"
#include "../../../src/dxvk/rtx_render/rtx_fork_material_derivation.h"

namespace dxvk {
  Logger Logger::s_instance("test_alpha_state.log");

  namespace {
    void require(bool condition, const char* message) {
      if (!condition) {
        throw DxvkError(message);
      }
    }

    FixedFunctionAlphaInput cutout(VkCompareOp op, uint8_t referenceValue) {
      FixedFunctionAlphaInput input;
      input.alphaTestCompareOp = op;
      input.alphaTestReferenceValue = referenceValue;
      return input;
    }

    FixedFunctionAlphaInput blended(VkBlendFactor source, VkBlendFactor destination) {
      FixedFunctionAlphaInput input;
      input.blendMode.enableBlending = VK_TRUE;
      input.blendMode.colorSrcFactor = source;
      input.blendMode.colorDstFactor = destination;
      input.blendMode.colorBlendOp = VK_BLEND_OP_ADD;
      return input;
    }

    CategoryFlags with(InstanceCategories first) {
      CategoryFlags flags;
      flags.set(first);
      return flags;
    }

    CategoryFlags with(InstanceCategories first, InstanceCategories second) {
      CategoryFlags flags = with(first);
      flags.set(second);
      return flags;
    }

    void testCutout(const MaterialData& game) {
      const CategoryFlags ignore = with(InstanceCategories::IgnoreAlphaChannel);
      const auto state = [&](VkCompareOp op, uint8_t reference, const CategoryFlags& categories) {
        return deriveAlphaState(cutout(op, reference), game, categories);
      };

      const AlphaStateDesc plain = state(VK_COMPARE_OP_GREATER, 127, CategoryFlags());
      require(!plain.isFullyOpaque && plain.alphaTestType == AlphaTestType::kGreater && plain.alphaTestReferenceValue == 127,
              "A cutout without the category must keep its test.");

      require(state(VK_COMPARE_OP_GREATER, 127, ignore).isFullyOpaque, "Greater than 127 passes at full alpha.");
      require(state(VK_COMPARE_OP_GREATER_OR_EQUAL, 255, ignore).isFullyOpaque, "At least 255 passes at full alpha.");
      require(state(VK_COMPARE_OP_NOT_EQUAL, 0, ignore).isFullyOpaque, "Not 0 passes at full alpha.");
      require(state(VK_COMPARE_OP_ALWAYS, 0, ignore).isFullyOpaque, "A surface without a test is solid.");
      require(!state(VK_COMPARE_OP_GREATER, 255, ignore).isFullyOpaque, "Greater than 255 never passes.");
      require(!state(VK_COMPARE_OP_LESS, 128, ignore).isFullyOpaque, "Less than 128 fails at full alpha.");
      require(!state(VK_COMPARE_OP_NEVER, 0, ignore).isFullyOpaque, "A test that never passes must stay.");

      require(!state(VK_COMPARE_OP_GREATER, 127, with(InstanceCategories::IgnoreAlphaChannel, InstanceCategories::AlphaBlendToCutout)).isFullyOpaque,
              "A forced cutout must stay one.");
    }

    void testBlending(const MaterialData& game) {
      const FixedFunctionAlphaInput alpha = blended(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
      require(!deriveAlphaState(alpha, game, CategoryFlags()).isFullyOpaque, "Alpha blending without the category must stay.");
      require(deriveAlphaState(alpha, game, with(InstanceCategories::IgnoreAlphaChannel)).isFullyOpaque, "Alpha blending at full alpha is solid.");

      const AlphaStateDesc decal = deriveAlphaState(alpha, game, with(InstanceCategories::IgnoreAlphaChannel, InstanceCategories::DecalStatic));
      require(!decal.isFullyOpaque && decal.isDecal, "A decal must keep its blending.");
      const AlphaStateDesc particle = deriveAlphaState(alpha, game, with(InstanceCategories::IgnoreAlphaChannel, InstanceCategories::Particle));
      require(!particle.isFullyOpaque && particle.isParticle, "A particle must keep its blending.");

      const FixedFunctionAlphaInput additive = blended(VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE);
      require(!deriveAlphaState(additive, game, with(InstanceCategories::IgnoreAlphaChannel)).isFullyOpaque, "Additive blending adds at full alpha too.");
    }

    void testMaterialWithItsOwnState(const MaterialData& game) {
      OpaqueMaterialData own = game.getOpaqueMaterialData();
      own.setUseLegacyAlphaState(false);
      own.setAlphaTestType(AlphaTestType::kGreater);
      own.setAlphaTestReferenceValue(100);
      const AlphaStateDesc state = deriveAlphaState(cutout(VK_COMPARE_OP_ALWAYS, 0), MaterialData(own), with(InstanceCategories::IgnoreAlphaChannel));
      require(!state.isFullyOpaque && state.alphaTestReferenceValue == 100, "A material's own alpha state must stay.");
    }
  }
}

int main() {
  try {
    // The tests read the options at their code defaults, without config files.
    dxvk::RtxOptionImpl::setInitialized(true);

    const dxvk::MaterialData game = dxvk::MaterialData::fromLegacy(dxvk::LegacyMaterialData());
    dxvk::testCutout(game);
    dxvk::testBlending(game);
    dxvk::testMaterialWithItsOwnState(game);
  } catch (const dxvk::DxvkError& error) {
    dxvk::Logger::err(error.message());
    return -1;
  }
  return 0;
}
