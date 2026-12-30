#pragma once

namespace xray::render::RENDER_NAMESPACE
{
class smapvis : public R_feedback
{
public:
    enum
    {
        state_counting = 0,
        state_working = 1,
        state_usingTC = 3,
    } state{state_counting};
    xr_vector<dxRender_Visual*> invisible;

    u32 frame_sleep{0};
    u32 test_count{0};
    u32 test_current{0};
    dxRender_Visual* testQ_V{nullptr};
    u32 testQ_id{0};
    u32 testQ_frame{0};
    int id{-1};

public:
    smapvis();
    ~smapvis();

    void invalidate();
    void begin(); // should be called before 'marker++' and before graph-build
    void end();
    void mark();
    void flushoccq(); // should be called when no rendering of light is supposed

    void resetoccq();

    IC bool sleep() { return RDevice().dwFrame > frame_sleep; }
    virtual void rfeedback_static(dxRender_Visual* V) override;
};
} // namespace xray::render::RENDER_NAMESPACE
