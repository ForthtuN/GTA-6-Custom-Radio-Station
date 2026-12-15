#pragma once
#include "menu_ui.hpp"
#include "menu_theme.hpp"
#include "menu_prompts.hpp"
#include <type_traits>
namespace fm::menu {
inline std::string short_text(const std::string &s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = max > 3 ? max - 3 : 0;
    while (n && (static_cast<unsigned char>(s[n]) & 0xc0) == 0x80) --n;
    return s.substr(0, n) + "...";
}
inline std::string text_end(const std::string &s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = s.size() - max + 3;
    while (n < s.size() && (static_cast<unsigned char>(s[n]) & 0xc0) == 0x80) ++n;
    return "..." + s.substr(n);
}
template<class Size> std::string fit_text(const std::string &s, float room, Size measure) {
    if (measure(s) <= room) return s;
    for (size_t n=s.size(); n>3; --n) {
        auto t=short_text(s,n-1);
        if (measure(t)<=room) return t;
    }
    return {};
}
// Stock geometry and controls are independent of the radio actions and the rendering backend.
template<class Box,class Text,class Thumb=std::nullptr_t,class Fit=std::nullptr_t,class Layer=std::nullptr_t>
void paint(const View &v,Box box,Text text,Motion motion={},Thumb tween=nullptr,Fit line_fit=nullptr,Layer tag=nullptr) {
    auto layer=[&](int id) {
        if constexpr(!std::is_same_v<Layer,std::nullptr_t>)tag(id);
    };
    if (!v.visible) return;
    const float fade=motion.scene/300.f;
    const float panel_alpha=v.exit_at && !v.exit_scene ? motion.exit_alpha/255.f : 1.f;
    auto color=[fade](unsigned c){return mix_rgb(0,c,fade);};
    auto tint=[&](unsigned c,float x,float y,float a){return color(mix_rgb(stock_gradient(x,y),c,a));};
    auto shape=[&](Area a,unsigned c,Shape kind=Shape::rect) {
        if constexpr(std::is_invocable_v<Box,float,float,float,float,unsigned,Shape>)
            box(a.x,a.y,a.w,a.h,c,kind);
        else box(a.x,a.y,a.w,a.h,c);
    };
    auto words=[&](float x,float y,const std::string &s,unsigned c,Face style=Face::body) {
        if (s.empty()) return;
        if constexpr(std::is_invocable_v<Text,float,float,const std::string&,unsigned,Face>)
            text(x,y,s,c,style);
        else text(x,y,s,c);
    };
    auto label=[&](float x,float y,const std::string &s,unsigned c=ink,Face style=Face::body) {
        auto rgb=color(c);
        if (prompt_face(style)) rgb=(rgb&0xffffff00u)|unsigned(255*fade+.5f);
        words(x,y,s,rgb,style);
    };
    auto button=[&](Area a,const std::string &s,Footer target) {
        const bool on=target==v.footer, hover=a.contains(v.mx,v.my);
        if (on || hover) {
            shape(a,color(on ? focus_fill : 0x7a5e85ff));
            if (on) shape({a.x,a.y+a.h-.002f,a.w,.002f},color(accent));
        }
        label(a.x+.006f,a.y+.004f,s,on ? focus_ink : ink,Face::compact_heading);
    };
    auto meter=[&](float x,float cy,float w,float position,float alpha,bool active) {
        const auto base=tint(meter_track,x,cy,alpha);
        const auto edge=tint(stroke,x,cy,alpha);
        const auto fill=tint(active ? accent : 0xe183aeff,x,cy,alpha);
        shape({x-.0008f,cy-.0066f,w+.0016f,.0132f},edge);
        shape({x,cy-.0052f,w,.0104f},base);
        if (position>=0) {
            const auto t=std::clamp(position,0.f,1.f);
            if (t>0) shape({x,cy-.0052f,w*t,.0104f},fill);
            const float handle=x+w*t;
            shape({handle-.0015f,cy-.010f,.003f,.020f},edge);
            shape({handle-.00075f,cy-.0084f,.0015f,.0168f},fill);
        }
    };
    // The first operation is the full-screen backdrop; its low byte is entrance brightness.
    shape({panel_x,panel_y,panel_w,panel_h},(gradient[3]&0xffffff00u)|unsigned(fade*255.f+.5f));
    label(list_x,title_y,v.tabs.empty() ? short_text(v.title,48) : v.advanced_scope ? "Advanced settings" : "FortuN Enhanced Radio",ink,Face::heading);
    const auto pad=v.xbox ? Face::prompt_xbox : Face::prompt_ps;
    if (!v.tabs.empty()) {
        constexpr float icon_y=tabs_y+(stock::tab_h-stock::prompt)/4320;
        label(list_x,icon_y,v.xbox ? "LB" : "L1",ink,pad);
        for (size_t i=0;i<v.tabs.size();++i) {
            const auto a=tab_area((int)i,v.tabs);
            const bool active=v.active_tab==(int)i;
            const float alpha=active ? 1.f : a.contains(v.mx,v.my) ? stock::off_edge : stock::off_alpha;
            shape(a,tint(stock::fill,a.x+a.w/2,a.y,alpha),active ? Shape::active_tab : Shape::tab);
            // Tab text is anchored at the center, not the left text origin.
            label(a.x+a.w/2,a.y+a.h/2,short_tab(v.tabs[i]),active ? stock::label_on : stock::label_off,Face::tab);
        }
        label(tab_area((int)v.tabs.size(),v.tabs).x,icon_y,v.xbox ? "RB" : "R1",ink,pad);
    }
    label(list_x,.868f,short_text(v.message,100),ink,Face::small);
    label(list_x,.912f,short_text(v.hint,100),muted,Face::small);
    auto hint_pair=[&](float x,const char *key,const char *control,Face device,const char *action) {
        label(x,hint_y,key,ink,Face::prompt_key);
        label(x+.018f,hint_y+.002f,"/",muted,Face::small);
        label(x+.026f,hint_y,control,ink,device);
        label(x+.047f,hint_y+.002f,action,body,Face::small);
    };
    if (v.recording_controller) {
        hint_pair(list_x,"Esc","RMB",Face::prompt_key,"Stop recording");
    } else if (v.recording_key) {
        hint_pair(list_x,"Esc",v.xbox ? "B" : "Circle",pad,"Stop recording");
    } else if (v.text_entry) {
        hint_pair(list_x,"Tab","D-pad",pad,"Move focus");
        hint_pair(.128f,"Enter",v.xbox ? "A" : "Cross",pad,"Select");
        hint_pair(.228f,"Esc",v.xbox ? "B" : "Circle",pad,"Cancel");
    } else {
        hint_pair(list_x,"WASD","D-pad",pad,"Navigate");
        hint_pair(.128f,"Enter",v.xbox ? "A" : "Cross",pad,"Select");
        hint_pair(.228f,"Esc",v.xbox ? "B" : "Circle",pad,"Back");
    }
    if (!v.tabs.empty()) {
        label(.322f,hint_y,"Tab",ink,Face::prompt_key);
        label(.344f,hint_y+.002f,"Switch tabs",body,Face::small);
    }
    if (v.slider_default || v.show_default) {
        const auto a=v.slider_default ? slider_default_button : editor_default_button;
        const bool on=v.footer==(v.slider_default ? Footer::inline_reset : Footer::reset);
        if(on || a.contains(v.mx,v.my)) {
            shape(a,color(0x583d65ff));
            shape({a.x,a.y+a.h-.002f,a.w,.002f},color(accent));
        }
        // In the text editor R types a letter, so show the shortcut only for sliders.
        if(v.slider_default)hint_pair(a.x+.006f,"R",v.xbox ? "X" : "Square",pad,"Restore default");
        else label(a.x+.006f,hint_y+.002f,"Restore default",body,Face::small);
    }
    const bool picker_value=v.editor && v.value.starts_with("Saved: ");
    if (v.stepper) {
        button(minus_button,"-",Footer::minus);
        button(plus_button,"+",Footer::plus);
        label(.156f,minus_button.y+.006f,text_end(v.value,32));
    } else if (!picker_value && !v.value.empty() && v.tabs.empty()) {
        label(list_x,.126f,text_end(v.value,62));
    }

    layer(-1); // stable panel chrome
    auto panel_label=[&](float x,float y,const std::string &s,Face style=Face::body) {
        if (panel_alpha>0) words(x,y,s,tint(style==Face::heading ? ink : body,x,y,panel_alpha),style);
    };
    if (v.paired_controls) {
        panel_label(list_x,info_heading_y,"Action",Face::heading);
        panel_label(keyboard_x,.175f,"Keyboard",Face::compact_heading);
        panel_label(controller_x,.175f,"Controller",Face::compact_heading);
    } else if (picker_value) {
        panel_label(list_x,info_heading_y,"Options",Face::heading);
    } else if (!v.tabs.empty()) {
        panel_label(list_x,info_heading_y,v.services_sections && v.first==0 ? "Library" : v.volume_sections && v.first==0 ? "Volume" : short_tab(v.title),Face::heading);
    }
    bool marked_footer=v.footer!=Footer::rows;
    for (size_t i=0;i<v.rows.size();++i) {
        layer(1+(int)i); // all components of a row move together
        const auto a=row_area((int)i,v.volume_sections || v.services_sections,v.first);
        const float age=list_age(motion,(int)i);
        if (!age || !panel_alpha) continue;
        const float alpha=panel_alpha*quad_out(age);
        const float y=a.y+.014f+row_offset(age), cy=a.y+a.h*.5f+row_offset(age);
        const bool on=!marked_footer && v.first+(int)i==v.selected;
        if ((v.volume_sections || v.services_sections) && v.first==0 && i==2)
            panel_label(list_x,a.y-section_h+.014f,v.services_sections ? "Playback services" : "Playback",Face::heading);
        if (on) shape(a,tint(focus_fill,a.x,a.y,alpha),Shape::selected);
        else shape({a.x,a.y+a.h,a.w,.0014f},tint(0xb694b8ff,a.x,a.y,alpha*.42f));
        const bool has_value=i<v.values.size() && !v.values[i].empty();
        const bool binding=v.paired_controls && i<v.controller_values.size() && !v.controller_values[i].empty();
        const bool restart=i<v.restart.size() && v.restart[i];
        const RowWidget widget=i<v.widgets.size() ? v.widgets[i] : RowWidget{};
        auto row_text=[&](float x,const std::string &s,Face style=Face::body) {
            auto rgb=tint(on ? focus_ink : body,x,y,alpha);
            if (prompt_face(style)) rgb=(rgb&0xffffff00u)|unsigned(255*fade*alpha+.5f);
            // Secondary labels are shorter; center their baseline against the body labels.
            words(x,y+(style==Face::small ? .0025f : 0.f),s,rgb,style);
        };
        const bool full_row=!binding && !has_value && !restart;
        row_text(a.x+row_inset,short_text(v.rows[i],full_row ? 383 : binding ? 31 : 42),
                 full_row ? Face::full_row : widget.kind==Widget::choice ? Face::choice_label : Face::body);
        if (binding) {
            const auto &key=v.values[i], &buttons=v.controller_values[i];
            row_text(keyboard_x,key,prompt_file(Face::prompt_key,key) ? Face::prompt_key : Face::small);
            const auto plus=buttons.find(" + ");
            if (plus==buttons.npos || !prompt_file(pad,buttons.substr(0,plus)) || !prompt_file(pad,buttons.substr(plus+3))) {
                row_text(controller_x,buttons,prompt_file(pad,buttons) ? pad : Face::small);
            } else {
                row_text(controller_x,buttons.substr(0,plus),pad);
                row_text(controller_x+.020f,"+",Face::small);
                row_text(controller_x+.031f,buttons.substr(plus+3),pad);
            }
        } else if (has_value) {
            const auto &value=v.values[i];
            switch(widget.kind) {
            case Widget::toggle_off:
            case Widget::toggle_on: {
                const bool up=widget.kind==Widget::toggle_on;
                row_text(.414f,value);
                // settings_list_item_toggle: 128 x 64, track inset 2, 42-unit thumb inset 12.
                constexpr float ux=1.f/3840, uy=1.f/2160, left=.455f;
                const float pos=widget.position<0.f ? float(up) : widget.position;
                const float thumb=left+(10.f+pos*62.f)*ux;
                shape({left,cy-30*uy,124*ux,60*uy},tint(on ? stroke : 0xd7c0ddff,left,cy,alpha),Shape::switch_track);
                if (up) shape({left+3*ux,cy-27*uy,118*ux,54*uy},tint(accent,left,cy,alpha),Shape::switch_part);
                auto knob=[&](float inset,float size,unsigned c) {
                    Area area{thumb+inset*ux,cy-size*.5f*uy,size*ux,size*uy};
                    if constexpr (!std::is_same_v<Thumb,std::nullptr_t>) {
                        if (widget.glide_at && !v.exit_at) {
                            area.x=left+(10.f+inset+widget.glide_from*62.f)*ux;
                            tween(area,c,widget.glide_at,(float(up)-widget.glide_from)*62.f*ux);
                            return;
                        }
                    }
                    shape(area,c,Shape::switch_part);
                };
                knob(0,42,tint(stroke,left,cy,alpha)); knob(3,36,tint(ink,left,cy,alpha));
                break;
            }
            case Widget::slider:
                meter(inline_min,cy,inline_max-inline_min,widget.position,alpha,on);
                row_text(number_x,value);
                break;
            case Widget::choice:
                row_text(choice_value_x,value);
                if (!widget.choices) row_text(trailing_start,"Choose",Face::trailing_body);
                else {
                    if (widget.choice) row_text(choice_index_x,std::to_string(widget.choice)+" / "+std::to_string(widget.choices),Face::small);
                    row_text(choice_arrow(a,false).x+.004f,"<");
                    row_text(choice_arrow(a,true).x+.004f,">");
                }
                break;
            default:
                if (v.editor && value=="Saved")
                    row_text(trailing_start,"Current",Face::trailing_body);
                else row_text(value_x,short_text(value,restart ? 16 : 23),v.editor ? Face::body : Face::small);
            }
        }
        if (restart && widget.kind==Widget::none)
            row_text(restart_x,"Restart",Face::small);
    }
    layer(-2); // scroll thumb
    if (v.total>page_size && panel_alpha>0.f) {
        const float h=list_scrollbar.h*page_size/(float)v.total;
        const float pos=list_scrollbar.y + (list_scrollbar.h-h)*
                        std::clamp(v.first/float(v.total-page_size),0.f,1.f);
        shape({list_scrollbar.x+.001f,pos,.0041f,h},tint(0x9e79a3ff,list_scrollbar.x,pos,panel_alpha),Shape::capsule);
    }
    layer(-1);
    if (v.total>0)
        panel_label(list_x,.801f,std::to_string(v.selected+1)+"  /  "+std::to_string(v.total),Face::body);

    layer(-3); // details
    const float info_fade=panel_alpha*std::clamp((float(motion.page)-33.f)/200.f,0.f,1.f);
    if (info_fade>0) {
        const int selected=v.selected-v.first;
        const auto &heading=!v.editor && selected>=0 && selected<(int)v.rows.size() && !v.description.empty()
                           ? v.rows[selected] : v.title;
        words(info_x,info_heading_y,short_text(heading,44),tint(ink,info_x,info_heading_y,info_fade),Face::heading);
        constexpr float line_y=row_y-stock::border/2160;
        shape({info_x,line_y,info_right-info_x,stock::border/2160},tint(accent,info_x,line_y,info_fade),Shape::rule);
        float y=.242f;
        auto paragraph=[&](const std::string &s,unsigned c) {
            if (s.empty()) return;
            std::string t=s;
            while (!t.empty() && y<.84f) {
                // Preserve the same explicit line breaks as the native help panel.
                const auto end=t.find('\n');
                if(end==0){y+=.012f;t.erase(0,1);continue;}
                size_t n;
                if constexpr (std::is_same_v<Fit,std::nullptr_t>) n=50;
                else n=line_fit(end==t.npos?t:t.substr(0,end));
                n=std::min(n,t.size());
                if(end<=n)n=end;
                else if (n<t.size()) {
                    // Prefer a natural break. Keep path separators and never split a UTF-8 character.
                    while (n && (static_cast<unsigned char>(t[n])&0xc0)==0x80) --n;
                    if (n) {
                        const auto br=t.find_last_of(" /\\_-",n-1);
                        if (br!=t.npos && br+1>=n/2) n=br+1;
                    } else {
                        n=1;
                        while (n<t.size() && (static_cast<unsigned char>(t[n])&0xc0)==0x80) ++n;
                    }
                }
                words(info_x,y,t.substr(0,n && t[n-1]==' ' ? n-1 : n),tint(c,info_x,y,info_fade),Face::body);
                y+=.033f;
                t.erase(0,n+(n==end));
                t.erase(0,t.find_first_not_of(' '));
            }
            y+=.012f;
        };
        paragraph(v.description,body);
        paragraph(v.note,body);
        if (picker_value) paragraph("Current: "+v.value.substr(7),ink);
        paragraph(v.defaults,ink);
        if (v.tabs.empty() || v.description.empty()) paragraph(v.detail,body);
        else if (!v.detail.empty()) {
            paragraph(v.detail,muted);
            const bool restart=selected>=0 && selected<(int)v.restart.size() && v.restart[selected];
            if (restart) paragraph("Requires a game restart.",muted);
            paragraph(v.value,body);
        }
    }
    if (!v.exit_scene && !v.system_cursor && v.mx>=0 && v.mx<1 && v.my>=0 && v.my<1)
        shape({v.mx,v.my,.004f,.009f},color(cursor_color));
}
} // namespace fm::menu
