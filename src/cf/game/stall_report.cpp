// The game side of the stall report (src/cf/include/cf/stall.h): which bases the process manager holds
// in each list, and what they wait on. A scene change that never finishes shows here: the scene being
// deleted with a child that is not, or a next scene that is never created.
#include <cf/stall.h>

#include <game/framework/f_base.hpp>
#include <game/framework/f_manager.hpp>
#include <game/game/d_main.hpp>
#include <game/game/d_scene_base.hpp>
#include <game/mLib/m_heap.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>

namespace {

struct TraceEntry {
    uint32_t ms;
    uint32_t id;
    uint32_t extra;
    uint16_t prof;
    uint8_t event;
    uint8_t phase;
    uint8_t state;
    uint8_t flags; // 1 delete requested, 2 deferred start, 4 deferred create retry
};
constexpr size_t kTrace = 8192;
TraceEntry g_trace[kTrace];
size_t g_traceNext = 0;
bool g_traceWrapped = false;

const char* EventName(int event) {
    switch (event) {
    case cf::game::TRACE_CONSTRUCT: return "made (parent id)";
    case cf::game::TRACE_RUN_CREATE: return "first create done";
    case cf::game::TRACE_CREATE_RESULT: return "create result (0 canceled, 1 error, 2 done, 3 waiting)";
    case cf::game::TRACE_RETRY_CREATE: return "create retry queued";
    case cf::game::TRACE_START_EXECUTE: return "deferred start";
    case cf::game::TRACE_DELETE_REQUEST: return "delete requested";
    case cf::game::TRACE_TO_DELETE_LIST: return "moved to the delete list";
    case cf::game::TRACE_DELETED: return "deleted";
    default: return "?";
    }
}

} // namespace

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

    static bool OnList(const fLiMgBaFuPr_c& list, const fBase_c* base) {
        for (fLiNdBaPr_c* node = list.getFirst(); node != nullptr; node = node->getNext()) {
            if (node->mpOwner == base) {
                return true;
            }
        }
        return false;
    }

    static bool OnAnyList(const fBase_c* base) {
        return OnList(fManager_c::m_deleteManage, base) || OnList(fManager_c::m_createManage, base) ||
               OnList(fManager_c::m_executeManage, base) || OnList(fManager_c::m_drawManage, base);
    }

    // Children of bases on the delete list that are on no list: nothing will ever delete them
    static std::vector<std::pair<fBase_c*, fBase_c*>> Orphans() {
        std::vector<std::pair<fBase_c*, fBase_c*>> out;
        for (fLiNdBaPr_c* node = fManager_c::m_deleteManage.getFirst(); node != nullptr; node = node->getNext()) {
            fBase_c* parent = node->mpOwner;
            if (parent == nullptr) {
                continue;
            }
            for (cTreeNd_c* c = parent->mMng.mConnectNode.getChild(); c != nullptr; c = c->getBrNext()) {
                fBase_c* child = static_cast<fTrNdBa_c*>(c)->mpOwner;
                if (child != nullptr && !OnAnyList(child)) {
                    out.emplace_back(parent, child);
                }
            }
        }
        return out;
    }

    static void Trace(std::vector<std::string>& out, uint32_t id) {
        const size_t count = g_traceWrapped ? kTrace : g_traceNext;
        const size_t first = g_traceWrapped ? g_traceNext : 0;
        int shown = 0;
        for (size_t i = 0; i < count && shown < 40; ++i) {
            const TraceEntry& e = g_trace[(first + i) % kTrace];
            if (e.id != id) {
                continue;
            }
            char buf[200];
            std::snprintf(buf, sizeof buf,
                          "  trace %u: %u ms %s %u | phase %u, state %u, delete requested %d, deferred start %d, "
                          "deferred create retry %d",
                          id, e.ms, EventName(e.event), e.extra, e.phase, e.state, (e.flags & 1) != 0,
                          (e.flags & 2) != 0, (e.flags & 4) != 0);
            out.emplace_back(buf);
            ++shown;
        }
        if (shown == 0) {
            out.push_back("  trace " + std::to_string(id) + ": nothing left in the ring");
        }
    }

    static void DescribeOrphans(std::vector<std::string>& out) {
        for (const auto& [parent, child] : Orphans()) {
            const fTrNdBa_c& tree = child->mMng.mConnectNode;
            char buf[320];
            std::snprintf(buf, sizeof buf,
                          "orphan: %u/%u, child of %u/%u, on no list | state %u, delete requested %d, deferred start "
                          "%d, deferred create retry %d | main node prev %p next %p, draw node prev %p next %p | tree "
                          "parent %s, its child %p, prev %p, next %p",
                          static_cast<unsigned>(child->mProfName), static_cast<unsigned>(child->mUniqueID),
                          static_cast<unsigned>(parent->mProfName), static_cast<unsigned>(parent->mUniqueID),
                          static_cast<unsigned>(child->mLifecycleState), child->mDeleteRequested ? 1 : 0,
                          child->mDeferExecute ? 1 : 0, child->mDeferRetryCreate ? 1 : 0,
                          static_cast<void*>(child->mMng.mMainNode.getPrev()),
                          static_cast<void*>(child->mMng.mMainNode.getNext()),
                          static_cast<void*>(child->mMng.mDrawNode.getPrev()),
                          static_cast<void*>(child->mMng.mDrawNode.getNext()),
                          tree.getParent() == &parent->mMng.mConnectNode ? "matches" : "DOES NOT MATCH",
                          static_cast<void*>(tree.getChild()), static_cast<void*>(tree.getBrPrev()),
                          static_cast<void*>(tree.getBrNext()));
            out.emplace_back(buf);
            Trace(out, static_cast<uint32_t>(child->mUniqueID));
            Trace(out, static_cast<uint32_t>(parent->mUniqueID));
        }
    }

    static bool Recover(std::vector<std::string>& log) {
        bool any = false;
        for (const auto& [parent, child] : Orphans()) {
            if (child->mMng.mConnectNode.getParent() != &parent->mMng.mConnectNode ||
                child->mMng.mConnectNode.getChild() != nullptr) {
                log.push_back("recovery: left " + std::to_string(child->mProfName) + "/" +
                              std::to_string(child->mUniqueID) + " alone (its tree links do not look right)");
                continue;
            }
            // On no list, so any links left in its nodes are stale: clear them before the connect pass unlinks it
            child->mMng.mMainNode.mpPrev = nullptr;
            child->mMng.mMainNode.mpNext = nullptr;
            child->mMng.mDrawNode.mpPrev = nullptr;
            child->mMng.mDrawNode.mpNext = nullptr;
            child->mDeferExecute = false;
            child->mDeferRetryCreate = false;
            // The next connect pass moves it to the delete list (whatever its state); then it is deleted as usual
            child->mDeleteRequested = true;
            log.push_back("recovery: put " + std::to_string(child->mProfName) + "/" +
                          std::to_string(child->mUniqueID) + " up for deletion so its parent " +
                          std::to_string(parent->mProfName) + "/" + std::to_string(parent->mUniqueID) +
                          " can finish");
            any = true;
        }
        return any;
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
        DescribeOrphans(out);
        return out;
    }
};

namespace cf {
namespace game {

std::vector<std::string> DescribeProcesses() {
    return CfStallReport::All();
}

bool RecoverStall(std::vector<std::string>& log) {
    return CfStallReport::Recover(log);
}

void TraceBase(int event, const void* base, unsigned prof, unsigned id, int phase, int state, bool deleteRequested,
               bool deferExecute, bool deferRetryCreate, unsigned extra) {
    (void)base;
    static const auto start = std::chrono::steady_clock::now();
    TraceEntry& e = g_trace[g_traceNext];
    e.ms = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    e.id = id;
    e.extra = extra;
    e.prof = static_cast<uint16_t>(prof);
    e.event = static_cast<uint8_t>(event);
    e.phase = static_cast<uint8_t>(phase);
    e.state = static_cast<uint8_t>(state);
    e.flags = static_cast<uint8_t>((deleteRequested ? 1 : 0) | (deferExecute ? 2 : 0) | (deferRetryCreate ? 4 : 0));
    if (++g_traceNext == kTrace) {
        g_traceNext = 0;
        g_traceWrapped = true;
    }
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
