#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <combaseapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <shlobj.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#if defined(ENABLE_NDI) && ENABLE_NDI
#include <Processing.NDI.Lib.h>
#endif

#if defined(ENABLE_DECKLINK) && ENABLE_DECKLINK
#include "DeckLinkAPI.h"
#endif

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace fs = std::filesystem;

namespace {

struct AppSettings {
    std::string channel_id = "ch-01";
    std::string channel_name = "Live Studio Main";
    std::string srt_mode = "caller";
    std::string srt_host = "185.18.235.47";
    int srt_port = 4000;
    int srt_latency_ms = 2850;
    std::string srt_streamid = "uAQCiBfWVJzEi6nS1qCIDRcXvNBCbf";
    std::string srt_passphrase = "";
    int output_choice = 2; // 0 = NDI Only, 1 = DeckLink SDI Only, 2 = Both
    int target_width = 1920;
    int target_height = 1080;
    int target_fps = 30;
    int audio_sample_rate = 48000;
    int audio_channels = 2;
    bool run_forever = true;
};

struct LiveTelemetry {
    std::atomic<bool> stream_active{false};
    std::atomic<uint64_t> total_bytes{0};
    std::atomic<uint64_t> video_frames{0};
    std::atomic<uint64_t> audio_chunks{0};
    std::atomic<uint64_t> ndi_frames{0};
    std::atomic<uint64_t> decklink_frames{0};

    std::mutex mtx;
    std::string status_text = "Idle - Ready to start";
    std::string last_error = "";
    int preview_w = 0;
    int preview_h = 0;
    uint64_t preview_seq = 0;
    std::vector<uint8_t> preview_rgba;
};

std::atomic<bool> g_worker_running{false};
std::atomic<bool> g_app_exit{false};
std::thread g_worker_thread;
LiveTelemetry g_telemetry;

// D3D11 Globals
ID3D11Device* g_pd3dDevice = nullptr;
ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
IDXGISwapChain* g_pSwapChain = nullptr;
ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

// Preview Texture Globals
ID3D11Texture2D* g_previewTex = nullptr;
ID3D11ShaderResourceView* g_previewSRV = nullptr;
int g_previewTexW = 0;
int g_previewTexH = 0;
uint64_t g_lastUploadedSeq = 0;

std::string EscapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}

std::string ExtractJsonString(const std::string& json, const std::string& key, const std::string& def) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return def;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return def;
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) return def;
    size_t end = pos + 1;
    while (end < json.size()) {
        if (json[end] == '\\' && end + 1 < json.size()) {
            end += 2;
            continue;
        }
        if (json[end] == '"') break;
        end++;
    }
    if (end >= json.size()) return def;
    return json.substr(pos + 1, end - (pos + 1));
}

int ExtractJsonInt(const std::string& json, const std::string& key, int def) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return def;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return def;
    size_t start = pos + 1;
    while (start < json.size() && (json[start] == ' ' || json[start] == '\t' || json[start] == '\n' || json[start] == '\r')) {
        start++;
    }
    size_t end = start;
    while (end < json.size() && (std::isdigit(static_cast<unsigned char>(json[end])) || json[end] == '-')) {
        end++;
    }
    if (end == start) return def;
    try {
        return std::stoi(json.substr(start, end - start));
    } catch (...) {
        return def;
    }
}

bool ExtractJsonBool(const std::string& json, const std::string& key, bool def) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return def;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return def;
    std::string tail = json.substr(pos + 1, 16);
    if (tail.find("true") != std::string::npos) return true;
    if (tail.find("false") != std::string::npos) return false;
    return def;
}

fs::path GetConfigFilePath() {
    PWSTR appDataPath = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appDataPath)) && appDataPath) {
        fs::path dir = fs::path(appDataPath) / "PlaylinkReceiver";
        CoTaskMemFree(appDataPath);
        std::error_code ec;
        fs::create_directories(dir, ec);
        return dir / "config.json";
    }
    return fs::current_path() / "config.json";
}

void SaveSettingsToDisk(const AppSettings& s) {
    fs::path p = GetConfigFilePath();
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return;

    std::string out_mode = (s.output_choice == 0) ? "ndi" : (s.output_choice == 1) ? "decklink" : "both";
    ofs << "{\n"
        << "  \"channel_id\": \"" << EscapeJson(s.channel_id) << "\",\n"
        << "  \"channel_name\": \"" << EscapeJson(s.channel_name) << "\",\n"
        << "  \"srt_mode\": \"" << EscapeJson(s.srt_mode) << "\",\n"
        << "  \"srt_host\": \"" << EscapeJson(s.srt_host) << "\",\n"
        << "  \"srt_port\": " << s.srt_port << ",\n"
        << "  \"srt_latency_ms\": " << s.srt_latency_ms << ",\n"
        << "  \"srt_streamid\": \"" << EscapeJson(s.srt_streamid) << "\",\n"
        << "  \"srt_passphrase\": \"" << EscapeJson(s.srt_passphrase) << "\",\n"
        << "  \"output_mode\": \"" << out_mode << "\",\n"
        << "  \"target_width\": " << s.target_width << ",\n"
        << "  \"target_height\": " << s.target_height << ",\n"
        << "  \"target_fps\": " << s.target_fps << ",\n"
        << "  \"audio_sample_rate\": " << s.audio_sample_rate << ",\n"
        << "  \"audio_channels\": " << s.audio_channels << ",\n"
        << "  \"run_forever\": " << (s.run_forever ? "true" : "false") << "\n"
        << "}\n";
}

AppSettings LoadSettingsFromDisk() {
    AppSettings s;
    fs::path p = GetConfigFilePath();
    if (!fs::exists(p)) return s;

    std::ifstream ifs(p, std::ios::binary);
    if (!ifs.is_open()) return s;

    std::stringstream ss;
    ss << ifs.rdbuf();
    std::string j = ss.str();

    s.channel_id = ExtractJsonString(j, "channel_id", s.channel_id);
    s.channel_name = ExtractJsonString(j, "channel_name", s.channel_name);
    s.srt_mode = ExtractJsonString(j, "srt_mode", s.srt_mode);
    s.srt_host = ExtractJsonString(j, "srt_host", s.srt_host);
    s.srt_port = ExtractJsonInt(j, "srt_port", s.srt_port);
    s.srt_latency_ms = ExtractJsonInt(j, "srt_latency_ms", s.srt_latency_ms);
    s.srt_streamid = ExtractJsonString(j, "srt_streamid", s.srt_streamid);
    s.srt_passphrase = ExtractJsonString(j, "srt_passphrase", s.srt_passphrase);

    std::string out_mode = ExtractJsonString(j, "output_mode", "both");
    if (out_mode == "ndi") s.output_choice = 0;
    else if (out_mode == "decklink") s.output_choice = 1;
    else s.output_choice = 2;

    s.target_width = ExtractJsonInt(j, "target_width", s.target_width);
    s.target_height = ExtractJsonInt(j, "target_height", s.target_height);
    s.target_fps = ExtractJsonInt(j, "target_fps", s.target_fps);
    s.audio_sample_rate = ExtractJsonInt(j, "audio_sample_rate", s.audio_sample_rate);
    s.audio_channels = ExtractJsonInt(j, "audio_channels", s.audio_channels);
    s.run_forever = ExtractJsonBool(j, "run_forever", s.run_forever);
    return s;
}

std::string BuildSrtUrl(const AppSettings& s) {
    std::string host = (s.srt_mode == "listener" && s.srt_host == "127.0.0.1") ? "0.0.0.0" : s.srt_host;
    std::string url = "srt://" + host + ":" + std::to_string(s.srt_port) +
                      "?mode=" + s.srt_mode +
                      "&latency=" + std::to_string(s.srt_latency_ms * 1000) +
                      "&transtype=live";
    if (!s.srt_streamid.empty()) {
        url += "&streamid=" + s.srt_streamid;
    }
    if (!s.srt_passphrase.empty()) {
        url += "&passphrase=" + s.srt_passphrase;
    }
    return url;
}

void SetTelemetryStatus(const std::string& status, const std::string& err = "") {
    std::lock_guard<std::mutex> lk(g_telemetry.mtx);
    g_telemetry.status_text = status;
    if (!err.empty()) g_telemetry.last_error = err;
}

void PublishPreviewFrameBGRA(const uint8_t* bgra, int w, int h, int stride) {
    if (!bgra || w <= 0 || h <= 0) return;
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y) {
        const uint8_t* src_row = bgra + static_cast<size_t>(y) * static_cast<size_t>(stride);
        uint8_t* dst_row = rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
        for (int x = 0; x < w; ++x) {
            dst_row[x * 4 + 0] = src_row[x * 4 + 2]; // R
            dst_row[x * 4 + 1] = src_row[x * 4 + 1]; // G
            dst_row[x * 4 + 2] = src_row[x * 4 + 0]; // B
            dst_row[x * 4 + 3] = 255;                // A
        }
    }
    std::lock_guard<std::mutex> lk(g_telemetry.mtx);
    g_telemetry.preview_w = w;
    g_telemetry.preview_h = h;
    g_telemetry.preview_rgba = std::move(rgba);
    g_telemetry.preview_seq++;
}

int FfmpegInterruptCb(void*) {
    return g_worker_running.load() ? 0 : 1;
}

// ============================================================================
// خيط الاستقبال عبر SRT وفك الترميز والإخراج إلى NDI / DeckLink SDI
// ============================================================================
void ReceiverWorkerLoop(AppSettings cfg) {
    avformat_network_init();

    bool enable_ndi = (cfg.output_choice == 0 || cfg.output_choice == 2);
    bool enable_decklink = (cfg.output_choice == 1 || cfg.output_choice == 2);

#if defined(ENABLE_NDI) && ENABLE_NDI
    NDIlib_send_instance_t ndi_sender = nullptr;
    bool ndi_ready = false;
    if (enable_ndi) {
        if (NDIlib_initialize()) {
            NDIlib_send_create_t desc{};
            desc.p_ndi_name = cfg.channel_name.c_str();
            desc.clock_video = false;
            desc.clock_audio = false;
            ndi_sender = NDIlib_send_create(&desc);
            ndi_ready = (ndi_sender != nullptr);
            if (!ndi_ready) {
                SetTelemetryStatus("NDI sender creation failed", "Failed to create NDI sender");
                NDIlib_destroy();
            }
        } else {
            SetTelemetryStatus("NDI initialize failed", "NDIlib_initialize() returned false");
        }
    }
#else
    bool ndi_ready = enable_ndi;
#endif

#if defined(ENABLE_DECKLINK) && ENABLE_DECKLINK
    HRESULT hr_co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool co_ok = SUCCEEDED(hr_co);
    IDeckLinkIterator* dl_iter = nullptr;
    IDeckLink* dl_dev = nullptr;
    IDeckLinkOutput* dl_out = nullptr;
    bool decklink_ready = false;

    if (enable_decklink) {
        if (SUCCEEDED(CoCreateInstance(CLSID_CDeckLinkIterator, nullptr, CLSCTX_ALL,
                                       IID_IDeckLinkIterator, reinterpret_cast<void**>(&dl_iter))) && dl_iter) {
            if (dl_iter->Next(&dl_dev) == S_OK && dl_dev) {
                if (dl_dev->QueryInterface(IID_IDeckLinkOutput, reinterpret_cast<void**>(&dl_out)) == S_OK && dl_out) {
                    BMDDisplayMode mode = bmdModeHD1080p30;
                    if (cfg.target_width == 1920 && cfg.target_height == 1080 && cfg.target_fps == 60) mode = bmdModeHD1080p6000;
                    else if (cfg.target_width == 1920 && cfg.target_height == 1080 && cfg.target_fps == 50) mode = bmdModeHD1080p50;
                    else if (cfg.target_width == 1920 && cfg.target_height == 1080 && cfg.target_fps == 25) mode = bmdModeHD1080p25;
                    else if (cfg.target_width == 1280 && cfg.target_height == 720 && cfg.target_fps == 60) mode = bmdModeHD720p60;
                    else if (cfg.target_width == 1280 && cfg.target_height == 720 && cfg.target_fps == 50) mode = bmdModeHD720p50;

                    if (dl_out->EnableVideoOutput(mode, bmdVideoOutputFlagDefault) == S_OK) {
                        dl_out->EnableAudioOutput(bmdAudioSampleRate48kHz, bmdAudioSampleType16bitInteger,
                                                static_cast<uint32_t>(cfg.audio_channels),
                                                bmdAudioOutputStreamContinuous);
                        decklink_ready = true;
                    } else {
                        SetTelemetryStatus("DeckLink video output failed", "EnableVideoOutput failed");
                    }
                }
            } else {
                SetTelemetryStatus("No DeckLink device found", "IDeckLinkIterator::Next returned no device");
            }
            dl_iter->Release();
        }
    }
#else
    bool decklink_ready = enable_decklink;
#endif

    std::string srt_url = BuildSrtUrl(cfg);

    while (g_worker_running.load()) {
        SetTelemetryStatus("Connecting to SRT: " + cfg.srt_host + ":" + std::to_string(cfg.srt_port));
        g_telemetry.stream_active.store(false);

        AVFormatContext* fmt_ctx = avformat_alloc_context();
        fmt_ctx->interrupt_callback.callback = FfmpegInterruptCb;
        fmt_ctx->interrupt_callback.opaque = nullptr;

        AVDictionary* opts = nullptr;
        av_dict_set(&opts, "timeout", "5000000", 0);

        if (avformat_open_input(&fmt_ctx, srt_url.c_str(), nullptr, &opts) < 0) {
            av_dict_free(&opts);
            avformat_free_context(fmt_ctx);
            if (!g_worker_running.load()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        av_dict_free(&opts);

        if (avformat_find_stream_info(fmt_ctx, nullptr) < 0) {
            avformat_close_input(&fmt_ctx);
            continue;
        }

        const AVCodec* v_dec = nullptr;
        int v_idx = av_find_best_stream(fmt_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &v_dec, 0);

        const AVCodec* a_dec = nullptr;
        int a_idx = av_find_best_stream(fmt_ctx, AVMEDIA_TYPE_AUDIO, -1, -1, &a_dec, 0);

        AVCodecContext* v_ctx = nullptr;
        SwsContext* sws_ctx = nullptr;
        AVFrame* v_raw = nullptr;
        AVFrame* v_bgra = nullptr;
        std::vector<uint8_t> bgra_buf;

        if (v_idx >= 0 && v_dec) {
            v_ctx = avcodec_alloc_context3(v_dec);
            avcodec_parameters_to_context(v_ctx, fmt_ctx->streams[v_idx]->codecpar);
            if (avcodec_open2(v_ctx, v_dec, nullptr) == 0) {
                sws_ctx = sws_getContext(v_ctx->width, v_ctx->height, v_ctx->pix_fmt,
                                         cfg.target_width, cfg.target_height, AV_PIX_FMT_BGRA,
                                         SWS_BILINEAR, nullptr, nullptr, nullptr);
                v_raw = av_frame_alloc();
                v_bgra = av_frame_alloc();
                int sz = av_image_get_buffer_size(AV_PIX_FMT_BGRA, cfg.target_width, cfg.target_height, 1);
                bgra_buf.resize(static_cast<size_t>(sz));
                av_image_fill_arrays(v_bgra->data, v_bgra->linesize, bgra_buf.data(),
                                     AV_PIX_FMT_BGRA, cfg.target_width, cfg.target_height, 1);
            }
        }

        AVCodecContext* a_ctx = nullptr;
        SwrContext* swr_ctx = nullptr;
        AVFrame* a_raw = nullptr;

        if (a_idx >= 0 && a_dec) {
            a_ctx = avcodec_alloc_context3(a_dec);
            avcodec_parameters_to_context(a_ctx, fmt_ctx->streams[a_idx]->codecpar);
            if (avcodec_open2(a_ctx, a_dec, nullptr) == 0) {
                AVChannelLayout out_ch{};
                av_channel_layout_default(&out_ch, cfg.audio_channels);
                swr_alloc_set_opts2(&swr_ctx, &out_ch, AV_SAMPLE_FMT_S16, cfg.audio_sample_rate,
                                    &a_ctx->ch_layout, a_ctx->sample_fmt, a_ctx->sample_rate,
                                    0, nullptr);
                if (swr_ctx) swr_init(swr_ctx);
                a_raw = av_frame_alloc();
            }
        }

        g_telemetry.stream_active.store(true);
        SetTelemetryStatus("Streaming live (" + cfg.channel_name + ")");

        AVPacket* pkt = av_packet_alloc();
        while (g_worker_running.load()) {
            int r = av_read_frame(fmt_ctx, pkt);
            if (r < 0) {
                SetTelemetryStatus("SRT stream interrupted - reconnecting...");
                break;
            }

            g_telemetry.total_bytes.fetch_add(static_cast<uint64_t>(pkt->size));

            if (v_ctx && sws_ctx && pkt->stream_index == v_idx) {
                if (avcodec_send_packet(v_ctx, pkt) == 0) {
                    while (avcodec_receive_frame(v_ctx, v_raw) == 0) {
                        sws_scale(sws_ctx, v_raw->data, v_raw->linesize, 0,
                                  v_ctx->height, v_bgra->data, v_bgra->linesize);
                        g_telemetry.video_frames.fetch_add(1);
                        PublishPreviewFrameBGRA(v_bgra->data[0], cfg.target_width, cfg.target_height, v_bgra->linesize[0]);

                        if (enable_ndi && ndi_ready) {
#if defined(ENABLE_NDI) && ENABLE_NDI
                            NDIlib_video_frame_v2_t vf{};
                            vf.xres = cfg.target_width;
                            vf.yres = cfg.target_height;
                            vf.FourCC = NDIlib_FourCC_type_BGRA;
                            vf.frame_rate_N = cfg.target_fps * 1000;
                            vf.frame_rate_D = 1000;
                            vf.picture_aspect_ratio = static_cast<float>(cfg.target_width) / static_cast<float>(cfg.target_height);
                            vf.frame_format_type = NDIlib_frame_format_type_progressive;
                            vf.p_data = v_bgra->data[0];
                            vf.line_stride_in_bytes = v_bgra->linesize[0];
                            NDIlib_send_send_video_v2(ndi_sender, &vf);
#endif
                            g_telemetry.ndi_frames.fetch_add(1);
                        }

                        if (enable_decklink && decklink_ready) {
#if defined(ENABLE_DECKLINK) && ENABLE_DECKLINK
                            IDeckLinkMutableVideoFrame* dl_frame = nullptr;
                            if (dl_out->CreateVideoFrame(cfg.target_width, cfg.target_height, v_bgra->linesize[0],
                                                       bmdFormat8BitBGRA, bmdFrameFlagDefault, &dl_frame) == S_OK && dl_frame) {
                                void* dst = nullptr;
                                if (dl_frame->GetBytes(&dst) == S_OK && dst) {
                                    std::memcpy(dst, v_bgra->data[0], static_cast<size_t>(v_bgra->linesize[0]) * static_cast<size_t>(cfg.target_height));
                                    dl_out->DisplayVideoFrameSync(dl_frame);
                                }
                                dl_frame->Release();
                            }
#endif
                            g_telemetry.decklink_frames.fetch_add(1);
                        }
                    }
                }
            } else if (a_ctx && swr_ctx && pkt->stream_index == a_idx) {
                if (avcodec_send_packet(a_ctx, pkt) == 0) {
                    while (avcodec_receive_frame(a_ctx, a_raw) == 0) {
                        int out_samples = static_cast<int>(av_rescale_rnd(
                            swr_get_delay(swr_ctx, a_ctx->sample_rate) + a_raw->nb_samples,
                            cfg.audio_sample_rate, a_ctx->sample_rate, AV_ROUND_UP));
                        std::vector<int16_t> pcm(static_cast<size_t>(out_samples * cfg.audio_channels));
                        uint8_t* out_ptrs[1] = { reinterpret_cast<uint8_t*>(pcm.data()) };
                        int conv = swr_convert(swr_ctx, out_ptrs, out_samples,
                                               const_cast<const uint8_t**>(a_raw->data), a_raw->nb_samples);
                        if (conv > 0) {
                            g_telemetry.audio_chunks.fetch_add(1);
#if defined(ENABLE_NDI) && ENABLE_NDI
                            if (enable_ndi && ndi_ready) {
                                NDIlib_audio_frame_interleaved_16s_t af{};
                                af.sample_rate = cfg.audio_sample_rate;
                                af.no_channels = cfg.audio_channels;
                                af.no_samples = conv;
                                af.p_audio_data = pcm.data();
                                NDIlib_send_send_audio_interleaved_16s(ndi_sender, &af);
                            }
#endif
#if defined(ENABLE_DECKLINK) && ENABLE_DECKLINK
                            if (enable_decklink && decklink_ready) {
                                uint32_t written = 0;
                                dl_out->WriteAudioSamplesSync(pcm.data(), static_cast<uint32_t>(conv), &written);
                            }
#endif
                        }
                    }
                }
            }

            av_packet_unref(pkt);
        }

        av_packet_free(&pkt);
        if (a_raw) av_frame_free(&a_raw);
        if (swr_ctx) swr_free(&swr_ctx);
        if (a_ctx) avcodec_free_context(&a_ctx);
        if (v_bgra) av_frame_free(&v_bgra);
        if (v_raw) av_frame_free(&v_raw);
        if (sws_ctx) sws_freeContext(sws_ctx);
        if (v_ctx) avcodec_free_context(&v_ctx);
        avformat_close_input(&fmt_ctx);

        if (!cfg.run_forever) break;
    }

#if defined(ENABLE_DECKLINK) && ENABLE_DECKLINK
    if (dl_out) { dl_out->DisableAudioOutput(); dl_out->DisableVideoOutput(); dl_out->Release(); }
    if (dl_dev) { dl_dev->Release(); }
    if (co_ok) { CoUninitialize(); }
#endif

#if defined(ENABLE_NDI) && ENABLE_NDI
    if (ndi_sender) { NDIlib_send_destroy(ndi_sender); }
    if (ndi_ready) { NDIlib_destroy(); }
#endif

    avformat_network_deinit();
    g_telemetry.stream_active.store(false);
    SetTelemetryStatus("Stopped cleanly");
}

void StartReceiver(const AppSettings& s) {
    if (g_worker_running.load()) return;
    g_worker_running.store(true);
    if (g_worker_thread.joinable()) g_worker_thread.join();
    g_worker_thread = std::thread(ReceiverWorkerLoop, s);
}

void StopReceiver() {
    g_worker_running.store(false);
    if (g_worker_thread.joinable()) {
        g_worker_thread.join();
    }
}

void UpdatePreviewTextureIfNeeded() {
    int w = 0, h = 0;
    uint64_t seq = 0;
    std::vector<uint8_t> rgba;

    {
        std::lock_guard<std::mutex> lk(g_telemetry.mtx);
        seq = g_telemetry.preview_seq;
        if (seq == g_lastUploadedSeq || g_telemetry.preview_rgba.empty()) return;
        w = g_telemetry.preview_w;
        h = g_telemetry.preview_h;
        rgba = g_telemetry.preview_rgba;
    }

    if (!g_pd3dDevice || w <= 0 || h <= 0) return;

    if (!g_previewTex || g_previewTexW != w || g_previewTexH != h) {
        if (g_previewSRV) { g_previewSRV->Release(); g_previewSRV = nullptr; }
        if (g_previewTex) { g_previewTex->Release(); g_previewTex = nullptr; }

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(w);
        desc.Height = static_cast<UINT>(h);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        if (SUCCEEDED(g_pd3dDevice->CreateTexture2D(&desc, nullptr, &g_previewTex)) && g_previewTex) {
            g_pd3dDevice->CreateShaderResourceView(g_previewTex, nullptr, &g_previewSRV);
            g_previewTexW = w;
            g_previewTexH = h;
        }
    }

    if (g_previewTex && g_pd3dDeviceContext) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(g_pd3dDeviceContext->Map(g_previewTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            const UINT row_bytes = static_cast<UINT>(w) * 4;
            for (int y = 0; y < h; ++y) {
                std::memcpy(static_cast<uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch,
                            rgba.data() + static_cast<size_t>(y) * row_bytes,
                            row_bytes);
            }
            g_pd3dDeviceContext->Unmap(g_previewTex, 0);
            g_lastUploadedSeq = seq;
        }
    }
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    if (SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer))) && pBackBuffer) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                                  createDeviceFlags, featureLevelArray, 2,
                                                  D3D11_SDK_VERSION, &sd, &g_pSwapChain,
                                                  &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res != S_OK) {
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                            createDeviceFlags, featureLevelArray, 2,
                                            D3D11_SDK_VERSION, &sd, &g_pSwapChain,
                                            &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    }
    if (res != S_OK) return false;

    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    if (g_previewSRV) { g_previewSRV->Release(); g_previewSRV = nullptr; }
    if (g_previewTex) { g_previewTex->Release(); g_previewTex = nullptr; }
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    switch (msg) {
    case WM_SIZE:
        if (g_pd3dDevice != nullptr && wParam != SIZE_MINIMIZED) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, static_cast<UINT>(LOWORD(lParam)),
                                        static_cast<UINT>(HIWORD(lParam)), DXGI_FORMAT_UNKNOWN, 0);
            CreateRenderTarget();
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        g_app_exit.store(true);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    WNDCLASSEXW wc{ sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, hInstance,
                    nullptr, nullptr, nullptr, nullptr, L"PlaylinkReceiverWnd", nullptr };
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowW(wc.lpszClassName, L"Playlink Receiver - SRT to NDI & DeckLink SDI",
                              WS_OVERLAPPEDWINDOW, 80, 80, 1280, 760,
                              nullptr, nullptr, wc.hInstance, nullptr);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    AppSettings settings = LoadSettingsFromDisk();

    char host_buf[128]{};
    char streamid_buf[256]{};
    char pass_buf[128]{};
    char channel_name_buf[128]{};

    std::snprintf(host_buf, sizeof(host_buf), "%s", settings.srt_host.c_str());
    std::snprintf(streamid_buf, sizeof(streamid_buf), "%s", settings.srt_streamid.c_str());
    std::snprintf(pass_buf, sizeof(pass_buf), "%s", settings.srt_passphrase.c_str());
    std::snprintf(channel_name_buf, sizeof(channel_name_buf), "%s", settings.channel_name.c_str());

    const char* srt_modes[] = { "caller", "listener" };
    int mode_idx = (settings.srt_mode == "listener") ? 1 : 0;

    const char* output_labels[] = { "NDI Output", "DeckLink SDI Output", "Both (NDI + DeckLink SDI)" };

    while (!g_app_exit.load()) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) {
                g_app_exit.store(true);
            }
        }
        if (g_app_exit.load()) break;

        UpdatePreviewTextureIfNeeded();

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(450, 710), ImGuiCond_FirstUseEver);
        ImGui::Begin("SRT & Output Controls", nullptr, ImGuiWindowFlags_NoCollapse);

        ImGui::Text("Channel & SRT Input");
        ImGui::Separator();
        ImGui::InputText("Channel / NDI Name", channel_name_buf, sizeof(channel_name_buf));
        ImGui::Combo("SRT Mode", &mode_idx, srt_modes, IM_ARRAYSIZE(srt_modes));
        ImGui::InputText("SRT Host / IP", host_buf, sizeof(host_buf));
        ImGui::InputInt("SRT Port", &settings.srt_port);
        ImGui::InputInt("Latency (ms)", &settings.srt_latency_ms);
        ImGui::InputText("Stream ID", streamid_buf, sizeof(streamid_buf));
        ImGui::InputText("Passphrase", pass_buf, sizeof(pass_buf), ImGuiInputTextFlags_Password);

        ImGui::Spacing();
        ImGui::Text("Output Target");
        ImGui::Separator();
        ImGui::RadioButton("NDI Only", &settings.output_choice, 0);
        ImGui::SameLine();
        ImGui::RadioButton("DeckLink SDI Only", &settings.output_choice, 1);
        ImGui::RadioButton("NDI + DeckLink SDI (Both)", &settings.output_choice, 2);

        ImGui::InputInt("Target Width", &settings.target_width);
        ImGui::InputInt("Target Height", &settings.target_height);
        ImGui::InputInt("Target FPS", &settings.target_fps);
        ImGui::Checkbox("Auto-Reconnect (Run Forever)", &settings.run_forever);

        ImGui::Spacing();
        ImGui::Separator();

        auto sync_settings = [&]() {
            settings.channel_name = channel_name_buf;
            settings.srt_mode = srt_modes[mode_idx];
            settings.srt_host = host_buf;
            settings.srt_streamid = streamid_buf;
            settings.srt_passphrase = pass_buf;
        };

        bool running = g_worker_running.load();
        if (!running) {
            if (ImGui::Button("Start Receiver", ImVec2(195, 38))) {
                sync_settings();
                SaveSettingsToDisk(settings);
                StartReceiver(settings);
            }
        } else {
            if (ImGui::Button("Stop Receiver", ImVec2(195, 38))) {
                StopReceiver();
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Save Settings", ImVec2(195, 38))) {
            sync_settings();
            SaveSettingsToDisk(settings);
            SetTelemetryStatus("Settings saved");
        }

        ImGui::Spacing();
        ImGui::Text("Active Output: %s", output_labels[settings.output_choice]);

        std::string st_copy, err_copy;
        {
            std::lock_guard<std::mutex> lk(g_telemetry.mtx);
            st_copy = g_telemetry.status_text;
            err_copy = g_telemetry.last_error;
        }
        ImGui::Text("Status: %s", st_copy.c_str());
        if (!err_copy.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "Last Issue: %s", err_copy.c_str());
        }

        ImGui::Separator();
        ImGui::Text("Bytes Received: %llu", static_cast<unsigned long long>(g_telemetry.total_bytes.load()));
        ImGui::Text("Video Frames:   %llu", static_cast<unsigned long long>(g_telemetry.video_frames.load()));
        ImGui::Text("Audio Chunks:   %llu", static_cast<unsigned long long>(g_telemetry.audio_chunks.load()));
        ImGui::Text("NDI Frames:     %llu", static_cast<unsigned long long>(g_telemetry.ndi_frames.load()));
        ImGui::Text("DeckLink SDI:   %llu", static_cast<unsigned long long>(g_telemetry.decklink_frames.load()));

        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2(474, 12), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(790, 710), ImGuiCond_FirstUseEver);
        ImGui::Begin("Live Preview", nullptr, ImGuiWindowFlags_NoCollapse);

        if (g_previewSRV && g_previewTexW > 0 && g_previewTexH > 0) {
            ImVec2 avail = ImGui::GetContentRegionAvail();
            float aspect = static_cast<float>(g_previewTexW) / static_cast<float>(g_previewTexH);
            float draw_w = avail.x;
            float draw_h = draw_w / aspect;
            if (draw_h > avail.y) {
                draw_h = avail.y;
                draw_w = draw_h * aspect;
            }
            ImGui::Image(reinterpret_cast<ImTextureID>(g_previewSRV), ImVec2(draw_w, draw_h));
        } else {
            ImGui::Text("Waiting for incoming SRT video frames...");
        }

        ImGui::End();

        ImGui::Render();
        const float clear_color[4] = { 0.10f, 0.12f, 0.15f, 1.00f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_pSwapChain->Present(1, 0);
    }

    StopReceiver();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}
