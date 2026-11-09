#pragma once

#include "map_part.hpp"
#include "project_part.hpp"
#include "text_part.hpp"

#include <th/export/cutscene_view.hpp>
#include <th/map/map.hpp>

#include <QObject>

#include <vector>

namespace th::app {

/// What the Cutscenes panel has picked of the open map: a body of item 120,
/// one of its tracks and one event on that track, and what a timeline is
/// resolved against. The pick goes when the map closes. A part of AppContext.
class CutscenePart : public QObject
{
    Q_OBJECT
public:
    /// A body, a track and an event of the open map. -1 stands for "none", so
    /// a body alone is a body with track and event at -1.
    struct CutsceneSelection
    {
        int body = -1;
        int track = -1;
        int event = -1;

        [[nodiscard]] bool operator==(const CutsceneSelection& other) const = default;
    };

    CutscenePart(const ProjectPart& project, const MapPart& map, const TextPart& text, QObject* parent = nullptr);

    /// Picks a body, a track or an event of the open map; out of range parts
    /// are taken down to -1. The inspector shows what the event points at and
    /// the viewport frames the cameras of the body.
    void select(const CutsceneSelection& selection);
    [[nodiscard]] const CutsceneSelection& selection() const { return m_cutscene; }
    /// The picked body, track and event of the open map, or null for each
    /// part the selection leaves out.
    [[nodiscard]] const map::CutsceneBody* body() const;
    [[nodiscard]] const map::CutsceneTrack* track() const;
    [[nodiscard]] const map::CutsceneEvent* event() const;
    /// The ids of the cameras the picked body cuts to, in the order its
    /// events name them, each id once; empty when no body is picked.
    [[nodiscard]] std::vector<u32> bodyCameras() const;
    /// The map, the string tables (when they are read) and the installation a
    /// timeline is resolved against, for whoever shows one.
    [[nodiscard]] exporter::CutsceneContext context() const;

signals:
    /// Another body, track or event was picked; the inspector and the viewport
    /// follow it.
    void cutsceneSelected();

private:
    const ProjectPart& m_project;
    const MapPart& m_map;
    const TextPart& m_text;
    CutsceneSelection m_cutscene;
};

} // namespace th::app
