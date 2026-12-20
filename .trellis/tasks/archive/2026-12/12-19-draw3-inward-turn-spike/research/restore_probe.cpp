// 仅验证 StrokeModeler 和临时停笔几何的取舍。无窗口，不链接 Draw3 控制器。
#include <ink_stroke_modeler/stroke_modeler.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace ink::stroke_model;
using Points = std::vector<Result>;

void require(bool ok) { if (!ok) { std::fprintf(stderr, "probe failed\n"); std::exit(2); } }
StrokeModelParams config(int fps, int mode) {
    StrokeModelParams p{};
    p.wobble_smoother_params = {.is_enabled=true, .timeout=Duration(2.5/fps),
        .speed_floor=7.5f, .speed_ceiling=40.f};
    p.position_modeler_params = {.spring_mass_constant=11.f/32400, .drag_constant=72.f};
    p.sampling_params = {.min_output_rate=fps==30?180.:fps==60?240.:fps==120?360.:480.,
        .end_of_stroke_stopping_distance=.001f, .end_of_stroke_max_iterations=20,
        .max_outputs_per_call=2000};
    p.stylus_state_modeler_params.use_stroke_normal_projection=true;
    KalmanPredictorParams k;
    k.process_noise=.05; k.measurement_noise=.01; k.min_stable_iteration=4;
    k.max_time_samples=fps==30?5:fps==60?10:fps==120?20:40;
    k.min_catchup_velocity=.5f; k.acceleration_weight=.5f; k.jerk_weight=.1f;
    k.prediction_interval=Duration(1./(fps==30?30:fps==60?45:fps==120?60:120));
    k.confidence_params={.desired_number_of_samples=fps==30?4:k.max_time_samples/2,
        .max_estimation_distance=.015f, .min_travel_speed=25.f, .max_travel_speed=125.f,
        .max_linear_deviation=.1f, .baseline_linearity_confidence=.4f};
    if (mode==0) p.prediction_params=DisabledPredictorParams{};
    if (mode==1) p.prediction_params=StrokeEndPredictorParams{};
    if (mode==2) p.prediction_params=k;
    return p;
}
Points move(StrokeModeler& m, double t, Vec2 q, float pressure=.6f) {
    Points out;
    auto s=m.Update({.event_type=t==0?Input::EventType::kDown:Input::EventType::kMove,
        .position=q,.time=Time(t),.pressure=pressure,.tilt=1.2f,.orientation=.1f},out);
    if (!s.ok()) { std::fprintf(stderr,"%s\n",s.ToString().c_str()); std::exit(3); }
    require(!out.empty());
    return out;
}
Points predict(StrokeModeler& m, int mode) {
    Points p;
    if(mode) require(m.Predict(p).ok());
    return p;
}
double norm(Vec2 a) { return std::hypot(double(a.x), double(a.y)); }
double dot(Vec2 a, Vec2 b) { return double(a.x)*b.x+double(a.y)*b.y; }
double distance(Vec2 a, Vec2 b, Vec2 q) {
    Vec2 v=b-a;
    double u=dot(v,v)>0 ? std::clamp(dot(q-a,v)/dot(v,v),0.,1.) : 0.;
    return norm(a+v*float(u)-q);
}
double turn(const Points& p) {
    double peak=0.;
    for(size_t i=2;i<p.size();++i) {
        Vec2 a=p[i-1].position-p[i-2].position, b=p[i].position-p[i-1].position;
        if(std::min(norm(a),norm(b))<.0001) continue;
        double angle=std::atan2(double(a.x)*b.y-double(a.y)*b.x,dot(a,b))*180./3.141592653589793;
        if(std::abs(angle)>std::abs(peak)) peak=angle;
    }
    return peak;
}
void append(Points& out,const Points& in){out.insert(out.end(),in.begin(),in.end());}

// 真停顿的对照。相同的两个报点同样可能来自一段缺包，单凭时间无法区分。
void pauseCases() {
    auto cfg=config(120,2);
    for(int ms:{25,50,80,120,200,300}) {
        StrokeModeler direct,held;
        require(direct.Reset(cfg).ok() && held.Reset(cfg).ok());
        Points a,b;
        for(int i=0;i<=24;++i) {
            Vec2 q(float(1500.*(i-24)/120),0);
            a=move(direct,i/120.,q);
            b=move(held,i/120.,q);
        }
        double gap=ms*.001;
        for(int i=3;i/120.<gap-1e-8;++i)
            append(b,move(held,.2+i/120.,{0,0}));
        for(int i=0;i<12;++i) {
            auto t=.2+gap+i/120.;
            Vec2 q(0,12.5f*(i+1));
            append(a,move(direct,t,q));
            append(b,move(held,t,q));
        }
        auto closest=[](const Points& pts) {
            double dist=1e9;
            for(size_t i=1;i<pts.size();++i)
                dist=std::min(dist,distance(pts[i-1].position,pts[i].position,{0,0}));
            return dist;
        };
        std::printf("right_angle_gap=%d direct_miss=%.3f natural_miss=%.3f\n",ms,closest(a),closest(b));
    }
    for(int fps:{30,60,120,240}) {
        StrokeModeler model;
        require(model.Reset(config(fps,2)).ok());
        Points r;
        double f=1./fps;
        for(int i=0;i<=fps;++i) r=move(model,i*f,{float(1000*(i*f-1)),0});
        double behind=-r.back().position.x,peak=0,stop=0;
        size_t count=0;
        model.Save();
        for(int i=1;i<=10*fps;++i) {
            if(i*f<=std::min(.040,2.5*f)) continue;
            r=move(model,1+i*f,{0,0});
            for(auto& p:r) peak=std::max(peak,double(p.position.x));
            count+=r.size();
            if(norm(r.back().position)<=.05 && norm(r.back().velocity)*f<=.05) {
                stop=i*f;
                break;
            }
        }
        require(stop>0);
        auto resume=move(model,1+stop+f,{5,0});
        model.Restore();
        Points huge;
        auto status=model.Update({.event_type=Input::EventType::kMove,.position={5,0},
            .time=Time(11),.pressure=.6f,.tilt=1.2f,.orientation=.1f},huge);
        std::printf("fps=%d lag=%.3f natural_overshoot=%.3f reached_ms=%.3f temporary_count=%zu compressed_resume=%zu uncompressed_10s_ok=%d outputs=%zu\n",
            fps,behind,peak,stop*1000,count,resume.size(),int(status.ok()),huge.size());
        if(!status.ok()) std::printf("%s\n",status.ToString().c_str());
    }
}


// 连续低频接触，含起笔样本不足、长间隔不入统计和重复使用同一快照槽。
void sparseCases() {
    int paths=0, restored=0, checked=0, afterStop=0, early=0, diff=0;
    for(int fps:{30,60,120,240}) for(int mode:{0,1,2})
    for(int meanMs:{33,50,80,120}) for(int jitter:{0,1}) {
        StrokeModeler a,b;
        auto cfg=config(fps,mode);
        require(a.Reset(cfg).ok() && b.Reset(cfg).ok());
        auto loc=[](double t){return Vec2(float(80*std::cos(10*t)),float(50*std::sin(10*t)));};
        auto pressure=[](double t){return .5f+.3f*float(std::cos(7*t));};
        double now=0, t=0, f=1./fps;
        std::vector<double> intervals;
        auto emit=[&](double time) {
            auto p=move(a,time,loc(time),pressure(time)), q=move(b,time,loc(time),pressure(time));
            if(p!=q || predict(a,mode)!=predict(b,mode)) ++diff;
            ++checked;
        };
        emit(0);
        ++paths;
        // 每帧读取最新位置，按成功消费的真实时间计算间隔。
        int k=0;
        auto nextGap=[&](){ const int j[]={0,14,-8,0,32,-4}; return (meanMs+jitter*j[k++%6])*.001; };
        double next=nextGap();
        bool saved=false, stopped=false;
        for(int i=1;i<=3*fps;++i) {
            now=i*f;
            double newest=t;
            while(next<=now+1e-10) {newest=next; next+=nextGap();}
            if(newest>t) {
                if(saved) { b.Restore(); ++restored; if(stopped) ++afterStop; saved=stopped=false; }
                if(newest-t<.05-1e-9) {
                    intervals.push_back(newest-t);
                    if(intervals.size()>16) intervals.erase(intervals.begin());
                }
                t=newest;
                emit(t);
                continue;
            }
            if(stopped) continue;
            auto sorted=intervals;
            std::sort(sorted.begin(),sorted.end());
            auto n=sorted.size();
            double median=n<4?f:(sorted[(n-1)/2]+sorted[n/2])*.5;
            double hold=std::clamp(2.5*median,f,.040);
            if(!saved && now-t<=hold) continue;
            if(!saved) {b.Save();saved=true;if(n<4)++early;}
            auto r=move(b,now,loc(t),pressure(t));
            (void)predict(b,mode);
            auto& tip=r.back();
            stopped=norm(tip.position-loc(t))<=.05 && norm(tip.velocity)*f<=.05;
        }
    }
    std::printf("sparse_paths=%d restores=%d short_history_saves=%d after_stop=%d batches=%d diff=%d\n",
        paths,restored,early,afterStop,checked,diff);
    require(restored>0 && diff==0);
}

int main() {
    sparseCases();
    pauseCases();
    int cases=0, tested=0, restoredFrames=0, mismatches=0, predDiff=0, frozen=0, beyond=0, byMode[3]={};
    size_t largest=0;
    for(int fps:{30,60,120,240}) for(int mode:{0,1,2})
    for(int sign:{-1,1}) for(double omega:{6.,20.,30.})
    for(int gap:{25,50,60,80,120,200,300}) {
        const double step=1./std::min(fps,60), frame=1./fps, dt=gap*.001;
        if(dt<step) continue;
        const double t0=12*step, phase=.003;
        auto at=[&](double t){return Vec2(float(60*std::cos(omega*(t-t0))),float(sign*60*std::sin(omega*(t-t0))));};
        StrokeModeler a,b,c;
        auto cfg=config(fps,mode);
        require(a.Reset(cfg).ok() && b.Reset(cfg).ok() && c.Reset(cfg).ok());
        Points base, trial, natural;
        for(int i=0;i<=12;++i) {
            auto r=move(a,i*step,at(i*step));
            require(r==move(b,i*step,at(i*step)));
            require(r==move(c,i*step,at(i*step)));
            if(i==12) base=trial=natural=r;
        }
        // 临时结果完全隔离。即使模型停稳，下一次连续移动仍可还原。
        bool saved=false;
        for(int i=0;phase+i*frame<dt-1e-9;++i) {
            double age=phase+i*frame;
            if(age<=std::max(frame,std::min(.040,2.5*step))) continue;
            if(!saved){b.Save();saved=true;}
            auto r=move(b,t0+age,at(t0));
            append(natural,move(c,t0+age,at(t0)));
            (void)predict(b,mode);
            auto& end=r.back();
            if(norm(end.position-at(t0))<=.05 && norm(end.velocity)*frame<=.05) {++frozen;break;}
        }
        ++cases;
        if(saved) {
            b.Restore(); ++tested; ++byMode[mode];
            if(gap>60) ++beyond;
        }
        for(int i=0;i<4;++i) {
            double t=t0+dt+i*step;
            auto u=move(a,t,at(t),.7f+.05f*i), v=move(b,t,at(t),.7f+.05f*i);
            if(u!=v) ++mismatches;
            if(predict(a,mode)!=predict(b,mode)) ++predDiff;
            if(saved) ++restoredFrames;
            append(base,u); append(trial,v);
            append(natural,move(c,t,at(t),.7f+.05f*i));
            largest=std::max(largest,u.size());
        }
        if(fps==120 && mode==2 && omega==20 && sign==1 && gap>=50) {
            double dist=1e9;
            for(size_t i=1;i<trial.size();++i) dist=std::min(dist,distance(trial[i-1].position,trial[i].position,at(t0)));
            std::printf("gap=%d baseline_turn=%.3f natural_turn=%.3f restored_turn=%.3f endpoint_distance=%.3f\n",gap,turn(base),turn(natural),turn(trial),dist);
        }
    }
    std::printf("cases=%d saved=%d by_mode=%d,%d,%d beyond60=%d settled=%d restored_batches=%d result_diff=%d prediction_diff=%d largest=%zu\n",cases,tested,byMode[0],byMode[1],byMode[2],beyond,frozen,restoredFrames,mismatches,predDiff,largest);
    return mismatches||predDiff||!tested||!frozen||!beyond;
}
