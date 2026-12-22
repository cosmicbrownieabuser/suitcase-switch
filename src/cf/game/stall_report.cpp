// The game side of the stall report (src/cf/include/cf/stall.h): which bases the process manager holds
// in each list, and what they wait on. A scene change that never finishes shows here: the scene being
// deleted with a child that is not, or a next scene that is never created.
#include <cf/stall.h>

#include <game/framework/f_base.hpp>
#include <game/framework/f_manager.hpp>
#include <game/game/d_main.hpp>
#include <game/game/d_scene_base.hpp>
#include <game/mLib/m_heap.hpp>

#include <cstdio>

struct CfStallReport {
    // " profile/id" for each base, "del" if its deletion was requested, and its first child if it has one
    static std::string Describe(const char* name, const fLiMgBaFuPr_c& list) {
        std::string line = std::string(name) + ":";
        int count = 0;
        for (fLiNdBaPr_c* node = list.getFirst(); node != nullptr; node = node->getNext()) {
            if (++count > 40) {
                continue;
            }
            const fBase_c* base = node->mpOwner;
            if (base == nullptr) {
                line += " (empty node)";
                continue;
            }
            char buf[96];
            const fBase_c* child = base->getConnectChild();
            if (child != nullptr) {
                std::snprintf(buf, sizeof buf, " %u/%u%s(child %u/%u%s)", static_cast<unsigned>(base->mProfName),
                              static_cast<unsigned>(base->mUniqueID), base->isDeleteRequested() ? " del " : " ",
                              static_cast<unsigned>(child->mProfName), static_cast<unsigned>(child->mUniqueID),
                              child->isDeleteRequested() ? " del" : "");
            } else {
                std::snprintf(buf, sizeof buf, " %u/%u%s", static_cast<unsigned>(base->mProfName),
                              static_cast<unsigned>(base->mUniqueID), base->isDeleteRequested() ? " del" : "");
            }
            line += buf;
        }
        if (count > 40) {
            line += " ... (" + std::to_string(count) + " in all)";
        } else if (count == 0) {
            line += " none";
        }
        return line;
    }

    static std::vector<std::string> All() {
        std::vector<std::string> out;
        char buf[160];
        const dScene_c* now = dScene_c::m_nowScene;
        std::snprintf(buf, sizeof buf,
                      "scene: next %u, next created %d, current %s%u | process manager stops %#x, game stop "
                      "reasons %#x",
                      static_cast<unsigned>(dScene_c::m_nextScene), dScene_c::m_sceneCreated ? 1 : 0,
                      now != nullptr ? "" : "none ", now != nullptr ? static_cast<unsigned>(now->mProfName) : 0u,
                      static_cast<unsigned>(fManager_c::m_StopProcInf), static_cast<unsigned>(dMain::sStopReason));
        out.emplace_back(buf);
        out.push_back(Describe("delete list", fManager_c::m_deleteManage));
        out.push_back(Describe("create list", fManager_c::m_createManage));
        out.push_back(Describe("execute list", fManager_c::m_executeManage));
        out.push_back(Describe("draw list", fManager_c::m_drawManage));
        out.push_back("heaps: " + cf::game::HeapSummary());
        return out;
    }
};

namespace cf {
namespace game {

std::vector<std::string> DescribeProcesses() {
    return CfStallReport::All();
}

std::string HeapSummary() {
    const auto one = [](const char* name, EGG::ExpHeap* heap) {
        char buf[96];
        if (heap == nullptr) {
            std::snprintf(buf, sizeof buf, "%s none", name);
        } else {
            std::snprintf(buf, sizeof buf, "%s %u KiB free (largest %zu KiB)", name, heap->getTotalFreeSize() / 1024u,
                          heap->getAllocatableSize(4) / 1024u);
        }
        return std::string(buf);
    };
    return one("archive heap", mHeap::g_archiveHeap) + ", " + one("command heap", mHeap::g_commandHeap);
}

} // namespace game
} // namespace cf
