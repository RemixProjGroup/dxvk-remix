/*
* Copyright (c) 2026, NVIDIA CORPORATION. All rights reserved.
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
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "rtx_camera_path.h"

namespace dxvk {

  // Plays, records and edits a camera path, with the Path tab of the camera window (documentation/FreeCamera.md,
  // "Camera paths"). RtFreeCamera owns it and moves the view as it says.
  class CameraPathEditor {
  public:
    // What the free camera tells in every frame. The places are in the world.
    struct Camera {
      free_camera::CameraShot shot;
      Vector3d worldUp { 0.0, 0.0, 1.0 };
      free_camera::ViewConvention convention;
      free_camera::WorldInfo world;
      // World units per meter.
      double meter = 1.0;
      // The free camera is on, so paths can move it.
      bool isFlying = false;
    };

    struct Step {
      free_camera::CameraShot shot;
      // The view jumped, so the images of earlier frames are of no use.
      bool cut = false;
    };

    // Advances the playback. Returns the view when the path moves the camera in this frame.
    std::optional<Step> advance(double seconds, const Camera& camera);
    // Adds the camera's view to a recording.
    void record(double seconds, const Camera& camera);

    bool isEmpty() const { return m_path.keys.empty(); }
    bool isPlaying() const { return m_isPlaying; }
    bool isRecording() const { return m_isRecording; }
    double getRecordedSeconds() const { return m_recordedSeconds; }

    void togglePlay(const Camera& camera);
    void toggleRecording(const Camera& camera);
    // Adds a key with the camera's view. Returns what happened, for a note on the screen.
    std::string addKey(const Camera& camera);
    // Stops everything that moves or watches the camera.
    void stop(const Camera& camera);

    // Draws the Path tab.
    void show(const Camera& camera);
    // Draws the path over the picture.
    void showInWorld(const Camera& camera) const;

  private:
    void rebuild();
    void useCamera(const Camera& camera);
    // Changes the path in one step that can be undone.
    template<typename Change>
    void changeAtOnce(const Change& change);
    void setPath(const free_camera::CameraPath& path);
    void finishRecording(const Camera& camera);
    void movePlayhead(double time);

    void showTimeline();
    void showPlayback(const Camera& camera);
    void showKeyButtons(const Camera& camera);
    void showSelectedKey();
    void showPathSettings();
    void showFiles(const Camera& camera);
    void save(const Camera& camera);
    void open(const Camera& camera, const std::string& name);

    free_camera::CameraPath m_path;
    free_camera::CameraPathSampler m_sampler;
    Vector3d m_worldUp { 0.0, 0.0, 1.0 };
    free_camera::ViewConvention m_convention;
    // When the camera passes each key.
    std::vector<double> m_passTimes;
    // Points along the path for its preview, and whether a cut ends at each of them.
    std::vector<std::pair<Vector3d, bool>> m_previewPoints;

    double m_playhead = 0.0;
    float m_playbackSpeed = 1.f;
    bool m_isPlaying = false;
    // The next frame shows the view at the playhead.
    bool m_goesToPlayhead = false;
    // The playback starts in the next frame, so its first view may be far away.
    bool m_startsPlaying = false;

    bool m_isRecording = false;
    double m_recordedSeconds = 0.0;
    std::vector<free_camera::PathKey> m_recordedKeys;

    std::optional<size_t> m_selectedKey;
    bool m_isDraggingKey = false;
    // The visible part of the timeline. Without one, it shows the whole path.
    std::optional<std::pair<double, double>> m_visibleTimes;
    // The visible part stays the same while the mouse drags in it.
    std::pair<double, double> m_shownTimes { 0.0, 1.0 };

    free_camera::PathHistory m_history;
    // Set while a widget changes the path, until the user lets it go.
    std::optional<free_camera::CameraPath> m_pathBeforeEdit;
    bool m_isChanged = false;

    bool m_isSaved = true;
    std::string m_fileName;
    std::vector<std::string> m_files;
    bool m_hasListedFiles = false;
    // Says what happened to the last file.
    std::string m_fileMessage;
  };

}
