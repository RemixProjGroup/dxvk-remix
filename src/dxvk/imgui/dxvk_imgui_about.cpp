/*
* Copyright (c) 2022-2026, NVIDIA CORPORATION. All rights reserved.
*
* Permission is hereby granted, free of charge, to any person obtaining a
* copy of this software and associated documentation files (the "Software"),
* to deal in the Software without restriction, including without limitation
* the rights to use, copy, modify, merge, publish, distribute, sublicense,
* and/or sell copies of the Software, and to permit persons to whom the
* Software is furnished to do so, subject to the following conditions:
*
* The above copyright notice and this permission notice shall be included in
* all copies or substantial portions of the Software.
*
* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
* IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
* FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
* THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
* LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
* FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
* DEALINGS IN THE SOFTWARE.
*/
#include "dxvk_imgui_about.h"

#include <version.h>

#include "imgui.h"
#include "dxvk_imgui.h"
#include "dxvk_device.h"
#include "dxvk_context.h"
#include "dxvk_objects.h"
#include "rtx_render/rtx_scene_manager.h"
#include "rtx_render/rtx_imgui.h"

#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dxvk {
  namespace {
    constexpr const char* kRemixPlusName = "Remix Plus";

    constexpr const char* kRemixPlusSummary =
      "Remix Plus is a heavily extended fork of NVIDIA RTX Remix, the runtime that brings path tracing to classic games. "
      "It keeps the RTX Remix renderer and adds:";

    constexpr const char* kRemixPlusAdditions[] = {
      "A physically based sky with atmosphere, clouds, haze and weather (NUMOS), including the sun, moon and night sky, and weather that follows the game's own.",
      "Faster scene handling: a retained scene that keeps unchanged objects from frame to frame, a faster D3D9 path (D3D9 v2) and lower CPU cost per frame.",
      "SHaRC indirect lighting and light BVH sampling, which keep scenes with many lights fast.",
      "Better decals and surface detail: parallax occlusion mapping, SCCR relief displacement, and decals and cut-out textures that no longer punch holes in the surfaces under them.",
      "DLSS-NR neural rendering with multi-pass evaluation.",
      "Crash reports that stay on your computer: a crash writes its report and logs to the rtx-remix\\logs folder, and nothing is uploaded."
    };

    constexpr const char* kRemixPlusDisclaimer =
      "Remix Plus is a community project. It is not an official NVIDIA product, and NVIDIA does not support or endorse it. "
      "The RTX Remix credits below belong to the NVIDIA RTX Remix project it is built on.";
  }

  void ImGuiAbout::update(const Rc<DxvkContext>& ctx) {
    m_secrets.update(ctx);
  }

  void ImGuiAbout::show(const Rc<DxvkContext>& ctx) {
    ImGui::PushItemWidth(250);

    // Remix Version Information

    const std::string productVersion = ImGUI::productVersion();
    if (!productVersion.empty()) {
      ImGui::Text("%s Version: %s", ImGUI::productName().c_str(), productVersion.c_str());
    }
    ImGui::TextUnformatted("Remix Plus Version: " DXVK_VERSION);
    ImGui::SameLine();

    const auto currentTime = std::chrono::steady_clock::now();
    const char* copyText;

    // Note: Somewhat wasteful to be checking the clock every frame like this when the copied timeout is not even
    // active, but simpler than keeping duplicate state around, and this code is only invoked when the About menu
    // is open anyways so it will have no performance impact on actual games using Remix.
    if (currentTime < m_copiedNotificationTimeout) {
      copyText = "Copied!";
    } else {
      copyText = "Copy to clipboard";
    }

    if (ImGui::SmallButton(copyText)) {
      ImGui::SetClipboardText(DXVK_VERSION);

      // Set a 2 second timeout for the copied notification
      m_copiedNotificationTimeout = currentTime + std::chrono::seconds(2);
    }

    // Remix Plus

    if (RemixGui::CollapsingHeader("Remix Plus", ImGuiTreeNodeFlags_DefaultOpen)) {
      const std::string& productName = ImGUI::productName();
      if (productName != kRemixPlusName) {
        ImGui::TextWrapped("%s is built on Remix Plus.", productName.c_str());
        ImGui::Spacing();
      }

      ImGUI::showDonateButton();
      ImGui::Spacing();

      ImGui::TextWrapped("%s", kRemixPlusSummary);
      ImGui::Spacing();

      for (const char* addition : kRemixPlusAdditions) {
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", addition);
      }

      ImGui::Spacing();
      ImGui::TextWrapped("%s", kRemixPlusDisclaimer);
    }

    // Remix Credits

    if (RemixGui::CollapsingHeader("Credits", ImGuiTreeNodeFlags_DefaultOpen)) {
      ImGui::TextUnformatted("Remix Plus is a community fork of NVIDIA RTX Remix.");
      ImGui::TextUnformatted("It is not affiliated with or endorsed by NVIDIA.");
      ImGui::TextUnformatted("RTX Remix is based on the DXVK project.");
      ImGui::TextWrapped("Remix Plus uses these NVIDIA RTX SDKs: DLSS (Super Resolution, Ray Reconstruction, Frame Generation), "
                         "RTX Direct Illumination (RTXDI), Real-Time Denoisers (NRD), Spatially Hashed Radiance Cache (SHaRC), "
                         "Neural Radiance Cache (NRC), RTX Character Rendering, RTX IO, Image Scaling and Reflex.");
      ImGui::TextWrapped("NVIDIA, RTX and DLSS are trademarks of NVIDIA Corporation.");
      ImGui::TextWrapped("It also uses AMD FidelityFX Super Resolution and Intel XeSS. Everyone else's work is listed in CREDITS.md "
                         "and ThirdPartyLicenses.txt.");
      ImGui::TextUnformatted("The people below are credited for their work on RTX Remix.");

      RemixGui::Separator();

      m_credits.show();
    }

    // Secret Code Section

    if (RemixGui::CollapsingHeader("Secrets")) {
      m_secrets.show(ctx);
    }

    ImGui::PopItemWidth();
  }

  ImGuiAbout::Credits::Credits()
    : m_sections({
      { "Github Contributors", // Sorted alphabetically by last name
        { "Lorenzo 'King Vulpes' Acevedo IV",
          "BrunchyChineapple",
          "Quinn 'Binq Adams' Baddams",
          "Samuel 'CR' Bowman'",
          "Alexis 'Sortifal' Bruneteau",
          "Ethan 'Xenthio' Cardwell",
          "Alexander 'xoxor4d' Engel",
          "James Horsley 'mmdanggg2'",
          "Kim 'Kim2091'",
          "Leonardo Leotte",
          "Enock Lubega",
          "Jeffrey 'skurtyyskirts' Munoz",
          "Nico Rodrigues-McKenna",
          "Friedrich 'pixelcluster' Vock",
          "James 'jdswebb' Webb",
          "David 'King David' Wiltos",
          "Dayton 'watbulb'",
          "Basil 'EliteCombineSoldier'",
          "TheGreatHMMMM",
          "TommyCreo"}},
      { "Engineering",
        { "Riley Alston",
          "Carlos Anguiano",
          "Xiangshun Bei",
          "Damien Bataille",
          "Sam Bourne",
          "David Driver-Gomm",
          "Alex Dunn",
          "Scott Fitzpatrick",
          "Nicholas Freybler",
          "Shona Gillard",
          "Mark Henderson",
          "Alexander Jaus",
          "Nicolas Kendall-Bar",
          "Emanuel Kozerski",
          "Peter Kristof",
          "Zachary Kupu",
          "Ed Leafe",
          "Lindsay Lutz",
          "Dmitriy Marshak",
          "Luis Mendez",
          "Pal Mezei",
          "Eugenio Naselli",
          "Yaobin Ouyang",
          "Alexey Panteleev",
          "Jerran Schmidt",
          "Sascha Sertel",
          "Jeremy Shopf",
          "Kamil Slawicki",
          "Nuno Subtil",
          "Ilya Terentiev",
          "Peter Thacker",
          "Sunny Thakkar",
          "Pierre-Olivier Trottier",
          "Sultim Tsyrendashiev",
          "Lakshmi Vengesanam",
          "Jasper Wilson"}},
      { "Art",
        { "Vernon Andres-Quentin",
          "Filippo Baraccani",
          "Kelsey Blanton",
          "Stan Brown",
          "Rafael Chies",
          "Derk Elshof",
          "Ivan Filipchenko",
          "Hunter Hazen",
          "Fred Hooper",
          "Vadym Kovalenko",
          "Max Kozhevnikov",
          "Gabriele Leone",
          "Evgeny Leonov",
          "Emmanuel Marshall",
          "Aleksey Semenov",
          "Ilya Shelementsev",
          "Dmytro Siromakha",
          "Oleksandr Smirnov",
          "Mostafa Sobhi",
          "Chase Telegin",
          "Oleksii Tronchuk"}},
      { "Production",
        { "Kelsey Blanton",
          "David Driver-Gomm",
          "Wendy Gram",
          "Jaakko Haapasalo",
          "Nyle Usmani"}},
      { "PR/Marketing",
        { "Tim Adams",
          "Brian Burke",
          "Andrew Iain Burnes",
          "Dave Janssen",
          "Jessie Lawrence",
          "Randy Niu",
          "Mike Pepe",
          "Mark Religioso",
          "Kris Rey",
          "Suroosh Taeb",
          "Chris Turner",
          "Keoki Young",
          "Jakob Zamora"}},
      { "Special Thanks",
        { "Alex Hyder",
          "Keith Li",
          "Jarvis McGee",
          "Liam Middlebrook",
          "Adam Moss",
          "Jason Paul",
          "Seth Schneider",
          "Mike Songy",
          "John Spitzer",
          "Sylvain Trottier",
          "--",
          "Everyone contributing to #ct-lss-classic-rtx",
          "Valve"}},
      { "In Memory",
        { "Landon Montgomery" }}
    }) {}

  void ImGuiAbout::Credits::show() {
    for (const auto& creditSection : m_sections) {
      ImGui::TextUnformatted(creditSection.sectionName);
      ImGui::Indent();
      for (const auto& name : creditSection.names) {
        ImGui::TextUnformatted(name);
      }
      ImGui::Unindent();
    }
  }

  void ImGuiAbout::Secrets::update(const Rc<DxvkContext>& ctx) {
    auto& iAssetReplacer =
      ctx->getCommonObjects()->getSceneManager().getAssetReplacer();
    if (iAssetReplacer->hasNewSecretReplacementInfo()) {
      const auto& secretReplacements = iAssetReplacer->getSecretReplacementInfo();
      m_organizedSecrets.clear();
      m_codeHashesToSecretPtrs.clear();
      m_assetHashesToSecretPtrs.clear();
      m_visibleHeaders.clear();
      m_validCodeHashesEntered.clear();
      for(auto [hash, secretReplacements] : secretReplacements) {
        for(auto& secretReplacement : secretReplacements) {
          const bool bUnlocked = 
            (m_validCodeHashesEntered.count(secretReplacement.unlockHash) > 0) ||
            (secretReplacement.unlockHash == 0x0);
          m_organizedSecrets[secretReplacement.header].push_back(Secret{
            secretReplacement, false, bUnlocked });
        }
      }
      for (auto& [header, secrets] : m_organizedSecrets) {
        m_visibleHeaders[header] = false;
        for (auto& secret : secrets) {
          if (secret.bUnlocked || secret.replacement.bDisplayBeforeUnlocked) {
            m_visibleHeaders[header] = true;
          }
          m_codeHashesToSecretPtrs[secret.replacement.unlockHash].push_back(&secret);
          m_assetHashesToSecretPtrs[secret.replacement.assetHash].push_back(&secret);
        }
      }
    }
    for(const auto validCodeHash : m_validCodeHashesEntered) {
      for(const auto* pSecret : m_codeHashesToSecretPtrs[validCodeHash]) {
      }
    }
  }

  void ImGuiAbout::Secrets::show(const Rc<DxvkContext>& ctx) {
    auto& iAssetReplacer =
      ctx->getCommonObjects()->getSceneManager().getAssetReplacer();
    showCodeHashEntry();
    for (auto& [header, secrets] : m_organizedSecrets) {
      if (m_visibleHeaders[header]) {
        ImGui::Indent();
        if (RemixGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
          for (auto& secret : secrets) {
            if (secret.bUnlocked) {
              if(RemixGui::Checkbox(secret.replacement.name.c_str(), &secret.bEnabled)) {
                if(secret.bEnabled && secret.replacement.bExclusiveReplacement) {
                  for(auto* const pOtherSecret : m_assetHashesToSecretPtrs[secret.replacement.assetHash]) {
                    pOtherSecret->bEnabled = (&secret == pOtherSecret);
                  }
                }
                iAssetReplacer->markVariantStatus(secret.replacement.assetHash,
                                                  secret.replacement.variantId,
                                                  secret.bEnabled);
              }
            } else if (secret.replacement.bDisplayBeforeUnlocked) {
              ImGui::Indent();
              ImGui::TextUnformatted(secret.replacement.name.c_str());
              ImGui::Unindent();
            }
          }
        }
        ImGui::Unindent();
      }
    }
  }

  void ImGuiAbout::Secrets::showCodeHashEntry() {
    ImGui::TextUnformatted("Codeword:");
    ImGui::SameLine();
    static char codewordBuf[32] = "";
    static auto sameLineAndButton = [&]() {
      ImGui::SameLine();
      return ImGui::Button("Enter");
    };
    if (ImGui::InputText(" " /*Cannot be empty string or else weird ImGUI assert*/,
                          codewordBuf,
                          IM_ARRAYSIZE(codewordBuf),
                          ImGuiInputTextFlags_EnterReturnsTrue)
        || sameLineAndButton()) {
      const XXH64_hash_t hashedCodeword = XXH3_64bits(&codewordBuf[0], strnlen(codewordBuf,IM_ARRAYSIZE(codewordBuf)));
      if((m_validCodeHashesEntered.count(hashedCodeword) == 0) &&
          (m_codeHashesToSecretPtrs.count(hashedCodeword) > 0)) {
        m_validCodeHashesEntered.insert(hashedCodeword);
        for(auto& pSecret : m_codeHashesToSecretPtrs.at(hashedCodeword)) {
          pSecret->bUnlocked = true;
        }
      }
    }
  }
}
