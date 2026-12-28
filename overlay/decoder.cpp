#include "decoder.h"
#include <dxva.h>
#include <array>
#include <numeric>

namespace {

// In which order the standards write down a square of numbers: along the diagonals, to and fro.
template <int N> constexpr std::array<uint8_t, N * N> diagonals() {
    std::array<uint8_t, N * N> order{};
    int n = 0;
    for (int d = 0; d < 2 * N - 1; d++)
        for (int i = 0; i <= d; i++) {
            const int row = d & 1 ? i : d - i, column = d - row;
            if (row < N && column < N) order[n++] = uint8_t(row * N + column);
        }
    return order;
}

// The parser and Direct3D describe a picture in different words.
DXVA_PicParams_H264 describeH264(const CUVIDPICPARAMS& p) {
    const auto& h = p.CodecSpecific.h264;
    DXVA_PicParams_H264 d{};
    d.wFrameWidthInMbsMinus1 = USHORT(p.PicWidthInMbs - 1);
    d.wFrameHeightInMbsMinus1 = USHORT(p.FrameHeightInMbs - 1);
    d.CurrPic.Index7Bits = UCHAR(p.CurrPicIdx);
    d.CurrPic.AssociatedFlag = p.field_pic_flag && p.bottom_field_flag;
    d.num_ref_frames = UCHAR(h.num_ref_frames);
    d.field_pic_flag = !!p.field_pic_flag;
    d.MbaffFrameFlag = h.MbaffFrameFlag && !p.field_pic_flag;
    d.residual_colour_transform_flag = !!h.residual_colour_transform_flag;
    d.chroma_format_idc = 1;
    d.RefPicFlag = !!p.ref_pic_flag;
    d.constrained_intra_pred_flag = !!h.constrained_intra_pred_flag;
    d.weighted_pred_flag = !!h.weighted_pred_flag;
    d.weighted_bipred_idc = USHORT(h.weighted_bipred_idc);
    d.MbsConsecutiveFlag = !h.fmo_aso_enable;
    d.frame_mbs_only_flag = !!h.frame_mbs_only_flag;
    d.transform_8x8_mode_flag = !!h.transform_8x8_mode_flag;
    d.IntraPicFlag = !!p.intra_pic_flag;
    d.bit_depth_luma_minus8 = h.bit_depth_luma_minus8;
    d.bit_depth_chroma_minus8 = h.bit_depth_chroma_minus8;
    d.Reserved16Bits = 3;  // the matrices are in the order of the standard
    for (int i = 0; i < 2; i++) d.CurrFieldOrderCnt[i] = h.CurrFieldOrderCnt[i];
    for (int i = 0; i < 16; i++) {
        const auto& e = h.dpb[i];
        if (e.PicIdx < 0 || !e.used_for_reference) {
            d.RefFrameList[i].bPicEntry = 0xFF;
            continue;
        }
        d.RefFrameList[i].Index7Bits = UCHAR(e.PicIdx);
        d.RefFrameList[i].AssociatedFlag = !!e.is_long_term;
        for (int k = 0; k < 2; k++) if (e.used_for_reference >> k & 1) d.FieldOrderCntList[i][k] = e.FieldOrderCnt[k];
        d.FrameNumList[i] = USHORT(e.FrameIdx);
        d.UsedForReferenceFlags |= UINT(e.used_for_reference & 3) << (2 * i);
        if (e.not_existing) d.NonExistingFrameFlags |= USHORT(1 << i);
    }
    d.pic_init_qs_minus26 = h.pic_init_qs_minus26;
    d.chroma_qp_index_offset = CHAR(h.chroma_qp_index_offset);
    d.second_chroma_qp_index_offset = CHAR(h.second_chroma_qp_index_offset);
    d.ContinuationFlag = 1;
    d.pic_init_qp_minus26 = CHAR(h.pic_init_qp_minus26);
    d.num_ref_idx_l0_active_minus1 = UCHAR(h.num_ref_idx_l0_active_minus1);
    d.num_ref_idx_l1_active_minus1 = UCHAR(h.num_ref_idx_l1_active_minus1);
    d.frame_num = USHORT(h.frame_num);
    d.log2_max_frame_num_minus4 = UCHAR(h.log2_max_frame_num_minus4);
    d.pic_order_cnt_type = UCHAR(h.pic_order_cnt_type);
    d.log2_max_pic_order_cnt_lsb_minus4 = UCHAR(h.log2_max_pic_order_cnt_lsb_minus4);
    d.delta_pic_order_always_zero_flag = UCHAR(h.delta_pic_order_always_zero_flag);
    d.direct_8x8_inference_flag = UCHAR(h.direct_8x8_inference_flag);
    d.entropy_coding_mode_flag = UCHAR(h.entropy_coding_mode_flag);
    d.pic_order_present_flag = UCHAR(h.pic_order_present_flag);
    d.num_slice_groups_minus1 = h.num_slice_groups_minus1;
    d.slice_group_map_type = h.slice_group_map_type;
    d.deblocking_filter_control_present_flag = UCHAR(h.deblocking_filter_control_present_flag);
    d.redundant_pic_cnt_present_flag = UCHAR(h.redundant_pic_cnt_present_flag);
    d.slice_group_change_rate_minus1 = USHORT(h.slice_group_change_rate_minus1);
    return d;
}

DXVA_Qmatrix_H264 weightsH264(const CUVIDH264PICPARAMS& h) {
    static constexpr auto four = diagonals<4>();
    static constexpr auto eight = diagonals<8>();
    DXVA_Qmatrix_H264 d;
    for (int m = 0; m < 6; m++) for (int i = 0; i < 16; i++) d.bScalingLists4x4[m][i] = h.WeightScale4x4[m][four[i]];
    for (int m = 0; m < 2; m++) for (int i = 0; i < 64; i++) d.bScalingLists8x8[m][i] = h.WeightScale8x8[m][eight[i]];
    return d;
}

DXVA_PicParams_HEVC describeHevc(const CUVIDPICPARAMS& p, int surfaces) {
    const auto& h = p.CodecSpecific.hevc;
    const int smallest = h.log2_min_luma_coding_block_size_minus3 + 3;
    DXVA_PicParams_HEVC d{};
    d.PicWidthInMinCbsY = USHORT(h.pic_width_in_luma_samples >> smallest);
    d.PicHeightInMinCbsY = USHORT(h.pic_height_in_luma_samples >> smallest);
    d.chroma_format_idc = 1;
    d.separate_colour_plane_flag = h.separate_colour_plane_flag;
    d.bit_depth_luma_minus8 = h.bit_depth_luma_minus8;
    d.bit_depth_chroma_minus8 = h.bit_depth_chroma_minus8;
    d.log2_max_pic_order_cnt_lsb_minus4 = h.log2_max_pic_order_cnt_lsb_minus4;
    d.CurrPic.Index7Bits = UCHAR(p.CurrPicIdx);
    d.sps_max_dec_pic_buffering_minus1 = UCHAR(std::min(15, surfaces - 1));
    d.log2_min_luma_coding_block_size_minus3 = h.log2_min_luma_coding_block_size_minus3;
    d.log2_diff_max_min_luma_coding_block_size = h.log2_diff_max_min_luma_coding_block_size;
    d.log2_min_transform_block_size_minus2 = h.log2_min_transform_block_size_minus2;
    d.log2_diff_max_min_transform_block_size = h.log2_diff_max_min_transform_block_size;
    d.max_transform_hierarchy_depth_inter = h.max_transform_hierarchy_depth_inter;
    d.max_transform_hierarchy_depth_intra = h.max_transform_hierarchy_depth_intra;
    d.num_short_term_ref_pic_sets = h.num_short_term_ref_pic_sets;
    d.num_long_term_ref_pics_sps = h.num_long_term_ref_pics_sps;
    d.num_ref_idx_l0_default_active_minus1 = h.num_ref_idx_l0_default_active_minus1;
    d.num_ref_idx_l1_default_active_minus1 = h.num_ref_idx_l1_default_active_minus1;
    d.init_qp_minus26 = h.init_qp_minus26;
    d.ucNumDeltaPocsOfRefRpsIdx = UCHAR(h.NumDeltaPocsOfRefRpsIdx);
    d.wNumBitsForShortTermRPSInSlice = USHORT(h.NumBitsForShortTermRPSInSlice);
    d.scaling_list_enabled_flag = h.scaling_list_enable_flag;
    d.amp_enabled_flag = h.amp_enabled_flag;
    d.sample_adaptive_offset_enabled_flag = h.sample_adaptive_offset_enabled_flag;
    d.pcm_enabled_flag = h.pcm_enabled_flag;
    if (h.pcm_enabled_flag) {
        d.pcm_sample_bit_depth_luma_minus1 = h.pcm_sample_bit_depth_luma_minus1;
        d.pcm_sample_bit_depth_chroma_minus1 = h.pcm_sample_bit_depth_chroma_minus1;
        d.log2_min_pcm_luma_coding_block_size_minus3 = h.log2_min_pcm_luma_coding_block_size_minus3;
        d.log2_diff_max_min_pcm_luma_coding_block_size = h.log2_diff_max_min_pcm_luma_coding_block_size;
        d.pcm_loop_filter_disabled_flag = h.pcm_loop_filter_disabled_flag;
    }
    d.long_term_ref_pics_present_flag = h.long_term_ref_pics_present_flag;
    d.sps_temporal_mvp_enabled_flag = h.sps_temporal_mvp_enabled_flag;
    d.strong_intra_smoothing_enabled_flag = h.strong_intra_smoothing_enabled_flag;
    d.dependent_slice_segments_enabled_flag = h.dependent_slice_segments_enabled_flag;
    d.output_flag_present_flag = h.output_flag_present_flag;
    d.num_extra_slice_header_bits = h.num_extra_slice_header_bits;
    d.sign_data_hiding_enabled_flag = h.sign_data_hiding_enabled_flag;
    d.cabac_init_present_flag = h.cabac_init_present_flag;
    d.constrained_intra_pred_flag = h.constrained_intra_pred_flag;
    d.transform_skip_enabled_flag = h.transform_skip_enabled_flag;
    d.cu_qp_delta_enabled_flag = h.cu_qp_delta_enabled_flag;
    d.pps_slice_chroma_qp_offsets_present_flag = h.pps_slice_chroma_qp_offsets_present_flag;
    d.weighted_pred_flag = h.weighted_pred_flag;
    d.weighted_bipred_flag = h.weighted_bipred_flag;
    d.transquant_bypass_enabled_flag = h.transquant_bypass_enabled_flag;
    d.tiles_enabled_flag = h.tiles_enabled_flag;
    d.entropy_coding_sync_enabled_flag = h.entropy_coding_sync_enabled_flag;
    d.uniform_spacing_flag = h.uniform_spacing_flag;
    d.loop_filter_across_tiles_enabled_flag = h.loop_filter_across_tiles_enabled_flag;
    d.pps_loop_filter_across_slices_enabled_flag = h.loop_filter_across_slices_enabled_flag;
    d.deblocking_filter_override_enabled_flag = h.deblocking_filter_override_enabled_flag;
    d.pps_deblocking_filter_disabled_flag = h.pps_deblocking_filter_disabled_flag;
    d.lists_modification_present_flag = h.lists_modification_present_flag;
    d.slice_segment_header_extension_present_flag = h.slice_segment_header_extension_present_flag;
    d.IrapPicFlag = h.IrapPicFlag;
    d.IdrPicFlag = h.IdrPicFlag;
    d.IntraPicFlag = !!p.intra_pic_flag;
    d.pps_cb_qp_offset = h.pps_cb_qp_offset;
    d.pps_cr_qp_offset = h.pps_cr_qp_offset;
    if (h.tiles_enabled_flag) {
        d.num_tile_columns_minus1 = h.num_tile_columns_minus1;
        d.num_tile_rows_minus1 = h.num_tile_rows_minus1;
        std::copy_n(h.column_width_minus1, std::size(d.column_width_minus1), d.column_width_minus1);
        std::copy_n(h.row_height_minus1, std::size(d.row_height_minus1), d.row_height_minus1);
    }
    d.diff_cu_qp_delta_depth = h.diff_cu_qp_delta_depth;
    d.pps_beta_offset_div2 = h.pps_beta_offset_div2;
    d.pps_tc_offset_div2 = h.pps_tc_offset_div2;
    d.log2_parallel_merge_level_minus2 = h.log2_parallel_merge_level_minus2;
    d.CurrPicOrderCntVal = h.CurrPicOrderCntVal;
    for (int i = 0; i < 15; i++) {
        if (h.RefPicIdx[i] < 0) d.RefPicList[i].bPicEntry = 0xFF;
        else {
            d.RefPicList[i].Index7Bits = UCHAR(h.RefPicIdx[i]);
            d.RefPicList[i].AssociatedFlag = !!h.IsLongTerm[i];
            d.PicOrderCntValList[i] = h.PicOrderCntVal[i];
        }
    }
    for (int i = 0; i < 8; i++) {
        d.RefPicSetStCurrBefore[i] = i < h.NumPocStCurrBefore ? h.RefPicSetStCurrBefore[i] : 0xFF;
        d.RefPicSetStCurrAfter[i] = i < h.NumPocStCurrAfter ? h.RefPicSetStCurrAfter[i] : 0xFF;
        d.RefPicSetLtCurr[i] = i < h.NumPocLtCurr ? h.RefPicSetLtCurr[i] : 0xFF;
    }
    return d;
}

DXVA_Qmatrix_HEVC weightsHevc(const CUVIDHEVCPICPARAMS& h) {
    DXVA_Qmatrix_HEVC d;
    static_assert(sizeof d.ucScalingLists0 == sizeof h.ScalingList4x4 && sizeof d.ucScalingLists3 == sizeof h.ScalingList32x32);
    memcpy(d.ucScalingLists0, h.ScalingList4x4, sizeof d.ucScalingLists0);
    memcpy(d.ucScalingLists1, h.ScalingList8x8, sizeof d.ucScalingLists1);
    memcpy(d.ucScalingLists2, h.ScalingList16x16, sizeof d.ucScalingLists2);
    memcpy(d.ucScalingLists3, h.ScalingList32x32, sizeof d.ucScalingLists3);
    memcpy(d.ucScalingListDCCoefSizeID2, h.ScalingListDCCoeff16x16, sizeof d.ucScalingListDCCoefSizeID2);
    memcpy(d.ucScalingListDCCoefSizeID3, h.ScalingListDCCoeff32x32, sizeof d.ucScalingListDCCoefSizeID3);
    return d;
}

// The noise that a film may ask for is left out: the pictures come as they are used for the ones after them.
DXVA_PicParams_AV1 describeAv1(const CUVIDPICPARAMS& p, int index, unsigned maxWidth, unsigned maxHeight) {
    const auto& a = p.CodecSpecific.av1;
    DXVA_PicParams_AV1 d{};
    d.width = a.width;
    d.height = a.height;
    d.max_width = std::max(a.width, maxWidth);
    d.max_height = std::max(a.height, maxHeight);
    d.CurrPicTextureIndex = UCHAR(index);
    d.superres_denom = UCHAR(a.use_superres ? a.coded_denom + 9 : 8);
    d.bitdepth = UCHAR(a.bit_depth_minus8 + 8);
    d.seq_profile = UCHAR(a.profile);
    d.tiles.cols = UCHAR(a.num_tile_cols);
    d.tiles.rows = UCHAR(a.num_tile_rows);
    d.tiles.context_update_id = USHORT(a.context_update_tile_id);
    std::copy_n(a.tile_widths, 64, d.tiles.widths);
    std::copy_n(a.tile_heights, 64, d.tiles.heights);
    auto& c = d.coding;
    c.use_128x128_superblock = a.use_128x128_superblock;
    c.intra_edge_filter = a.enable_intra_edge_filter;
    c.interintra_compound = a.enable_interintra_compound;
    c.masked_compound = a.enable_masked_compound;
    c.warped_motion = a.allow_warped_motion;
    c.dual_filter = a.enable_dual_filter;
    c.jnt_comp = a.enable_jnt_comp;
    c.screen_content_tools = a.allow_screen_content_tools;
    c.integer_mv = a.force_integer_mv;
    c.cdef = a.enable_cdef;
    c.restoration = a.enable_restoration;
    c.intrabc = a.allow_intrabc;
    c.high_precision_mv = a.allow_high_precision_mv;
    c.switchable_motion_mode = a.switchable_motion_mode;
    c.filter_intra = a.enable_filter_intra;
    c.disable_frame_end_update_cdf = a.disable_frame_end_update_cdf;
    c.disable_cdf_update = a.disable_cdf_update;
    c.reference_mode = a.reference_mode;
    c.skip_mode = a.skip_mode;
    c.reduced_tx_set = a.reduced_tx_set;
    c.superres = a.use_superres;
    c.tx_mode = a.tx_mode;
    c.use_ref_frame_mvs = c.enable_ref_frame_mvs = a.use_ref_frame_mvs;
    c.reference_frame_update = 1;
    d.format.frame_type = UCHAR(a.frame_type);
    d.format.show_frame = UCHAR(a.show_frame);
    d.format.showable_frame = !a.show_frame || a.frame_type;
    d.format.subsampling_x = UCHAR(a.subsampling_x);
    d.format.subsampling_y = UCHAR(a.subsampling_y);
    d.format.mono_chrome = UCHAR(a.mono_chrome);
    d.order_hint = UCHAR(a.frame_offset);
    d.order_hint_bits = UCHAR(a.enable_order_hint ? a.order_hint_bits_minus1 + 1 : 0);
    // The parser says in which surface each picture lies that this one refers to, Direct3D wants its place in the list.
    for (int i = 0; i < 8; i++) d.RefFrameMapTextureIndex[i] = a.ref_frame_map[i];
    d.primary_ref_frame = 7;  // none
    for (int i = 0; i < 7; i++) {
        auto& to = d.frame_refs[i];
        to.Index = 0xFF;
        if (a.frame_type == 0 || a.frame_type == 2) continue;
        const auto at = std::ranges::find(a.ref_frame_map, a.ref_frame[i].index);
        to.width = a.ref_frame[i].width;
        to.height = a.ref_frame[i].height;
        if (at != std::end(a.ref_frame_map)) to.Index = UCHAR(at - a.ref_frame_map);
        if (d.primary_ref_frame == 7 && a.ref_frame[i].index == a.primary_ref_frame) d.primary_ref_frame = UCHAR(i);
        to.wminvalid = a.global_motion[i].invalid;
        to.wmtype = a.global_motion[i].wmtype;
        std::copy_n(a.global_motion[i].wmmat, 6, to.wmmat);
    }
    auto& l = d.loop_filter;
    std::copy_n(a.loop_filter_level, 2, l.filter_level);
    l.filter_level_u = a.loop_filter_level_u;
    l.filter_level_v = a.loop_filter_level_v;
    l.sharpness_level = a.loop_filter_sharpness;
    l.mode_ref_delta_enabled = a.loop_filter_delta_enabled;
    l.mode_ref_delta_update = a.loop_filter_delta_update;
    l.delta_lf_multi = a.delta_lf_multi;
    l.delta_lf_present = a.delta_lf_present;
    std::copy_n(a.loop_filter_ref_deltas, 8, l.ref_deltas);
    std::copy_n(a.loop_filter_mode_deltas, 2, l.mode_deltas);
    l.delta_lf_res = a.delta_lf_res;
    for (int i = 0; i < 3; i++) {
        l.frame_restoration_type[i] = a.lr_type[i];
        l.log2_restoration_unit_size[i] = USHORT(a.lr_unit_size[i] + 5);
    }
    auto& q = d.quantization;
    q.delta_q_present = a.delta_q_present;
    q.delta_q_res = a.delta_q_res;
    q.base_qindex = a.base_qindex;
    q.y_dc_delta_q = a.qp_y_dc_delta_q;
    q.u_dc_delta_q = a.qp_u_dc_delta_q;
    q.v_dc_delta_q = a.qp_v_dc_delta_q;
    q.u_ac_delta_q = a.qp_u_ac_delta_q;
    q.v_ac_delta_q = a.qp_v_ac_delta_q;
    q.qm_y = a.using_qmatrix ? a.qm_y : 0xFF;
    q.qm_u = a.using_qmatrix ? a.qm_u : 0xFF;
    q.qm_v = a.using_qmatrix ? a.qm_v : 0xFF;
    d.cdef.damping = a.cdef_damping_minus_3;
    d.cdef.bits = a.cdef_bits;
    for (int i = 0; i < 8; i++) {
        d.cdef.y_strengths[i].primary = a.cdef_y_strength[i] & 15;
        d.cdef.y_strengths[i].secondary = a.cdef_y_strength[i] >> 4;
        d.cdef.uv_strengths[i].primary = a.cdef_uv_strength[i] & 15;
        d.cdef.uv_strengths[i].secondary = a.cdef_uv_strength[i] >> 4;
    }
    d.interp_filter = UCHAR(a.interp_filter);
    auto& s = d.segmentation;
    s.enabled = a.segmentation_enabled;
    s.update_map = a.segmentation_update_map;
    s.update_data = a.segmentation_update_data;
    s.temporal_update = a.segmentation_temporal_update;
    for (int i = 0; i < 8; i++) s.feature_mask[i].mask = a.segmentation_feature_mask[i];
    static_assert(sizeof s.feature_data == sizeof a.segmentation_feature_data);
    memcpy(s.feature_data, a.segmentation_feature_data, sizeof s.feature_data);
    return d;
}

}  // namespace

ComPtr<ID3D11Device> nvidiaDevice() {
    ComPtr<IDXGIFactory1> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)), "graphics");
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; i++, adapter.Reset()) {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if (desc.VendorId != 0x10DE) continue;
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "graphics");
        ComPtr<ID3D11Multithread> safe;
        if (SUCCEEDED(context.As(&safe))) safe->SetMultithreadProtected(TRUE);
        ComPtr<IDXGIDevice> priority;
        if (SUCCEEDED(device.As(&priority))) priority->SetGPUThreadPriority(-7);  // whatever else is to be drawn comes first
        return device;
    }
    throw Failure{E_NOINTERFACE, "this needs an NVIDIA card"};
}

VideoDecoder::Reader::Reader() : library(LoadLibraryExW(L"nvcuvid.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    if (!library) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "no NVIDIA decoder on this computer"};
    create = (tcuvidCreateVideoParser*)GetProcAddress(library, "cuvidCreateVideoParser");
    destroy = (tcuvidDestroyVideoParser*)GetProcAddress(library, "cuvidDestroyVideoParser");
    parse = (tcuvidParseVideoData*)GetProcAddress(library, "cuvidParseVideoData");
    if (create && destroy && parse) return;
    FreeLibrary(library);
    throw Failure{E_NOINTERFACE, "the NVIDIA driver is too old"};
}

VideoDecoder::Reader::~Reader() { FreeLibrary(library); }

VideoDecoder::VideoDecoder(ID3D11Device* device, const Movie::Track& track) : track_(track), device_(device) {
    if (track.type == "avc1" || track.type == "avc3") codec_ = cudaVideoCodec_H264;
    else if (track.type == "hvc1" || track.type == "hev1") codec_ = cudaVideoCodec_HEVC;
    else if (track.type == "av01") codec_ = cudaVideoCodec_AV1;
    else throw Failure{E_NOTIMPL, "video of the type " + track.type};
    device->GetImmediateContext(&drawing_);
    check(device->QueryInterface(IID_PPV_ARGS(&video_)), "a card that decodes video");
    check(drawing_.As(&context_), "a card that decodes video");
    // Some files refer to pictures that are shown later. The parser puts the pictures in order and gives them the
    // time stamps in rising order, too, whatever packet they came with. So the stamp has to be the place in that order.
    if (auto& p = track.pieces; !std::ranges::is_sorted(p, {}, &Movie::Piece::time)) {
        order_.resize(p.size());
        rank_.resize(p.size());
        std::iota(order_.begin(), order_.end(), 0u);
        std::ranges::stable_sort(order_, {}, [&](uint32_t i) { return p[i].time; });
        for (uint32_t i = 0; i < order_.size(); i++) rank_[order_[i]] = i;
    }
}

VideoDecoder::~VideoDecoder() {
    if (parser_) reader_.destroy(parser_);
}

void VideoDecoder::restart() {
    if (parser_) reader_.destroy(std::exchange(parser_, nullptr));
    CUVIDPARSERPARAMS p{};
    p.CodecType = codec_;
    p.ulMaxNumDecodeSurfaces = 1;     // the first call of begin() tells how many there really are
    p.ulMaxDisplayDelay = order_.empty() ? 0 : 4;
    p.pUserData = this;
    p.pfnSequenceCallback = [](void* self, CUVIDEOFORMAT* f) { return ((VideoDecoder*)self)->guarded([&] { return ((VideoDecoder*)self)->begin(*(const CUVIDEOFORMATEX*)f); }); };
    p.pfnDecodePicture = [](void* self, CUVIDPICPARAMS* picture) { return ((VideoDecoder*)self)->guarded([&] { return ((VideoDecoder*)self)->decode(*picture); }); };
    p.pfnDisplayPicture = [](void* self, CUVIDPARSERDISPINFO* shown) { return ((VideoDecoder*)self)->guarded([&] { return ((VideoDecoder*)self)->show(shown); }); };
    if (const CUresult result = reader_.create(&parser_, &p)) throw Failure{E_FAIL, "the reader of the video data " + std::to_string((int)result)};
    begins_ = true;
    entries_ = 0;
}

void VideoDecoder::feed(HANDLE file, size_t number) {
    const auto& piece = track_.pieces[number];
    const size_t before = begins_ ? track_.headers.size() : 0;
    data_.resize(before + piece.size);
    if (before) memcpy(data_.data(), track_.headers.data(), before);
    begins_ = false;
    if (!readFrom(file, piece.at, data_.data() + before, piece.size)) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "reading the file"};
    if (track_.lengthBytes) startCodes(before);
    // HEVC: what comes behind a key frame but is shown before it may refer to pictures before it. Where everything begins with
    // that key frame, the driver leaves these out but goes on counting them, and the next ones get the wrong time stamps.
    if (codec_ == cudaVideoCodec_HEVC) {
        if (kind_ >= 16 && kind_ < 24) entries_ = kind_ < 19 ? 1 : std::min(entries_ + 1, 2);
        else if ((kind_ == 8 || kind_ == 9) && entries_ < 2) return;
    }
    CUVIDSOURCEDATAPACKET packet{};
    packet.flags = CUVID_PKT_TIMESTAMP | CUVID_PKT_ENDOFPICTURE;
    packet.payload = data_.data();
    packet.payload_size = (tcu_ulong)data_.size();
    packet.timestamp = rank_.empty() ? (CUvideotimestamp)number : rank_[number];
    send(packet);
}

void VideoDecoder::finish() {
    CUVIDSOURCEDATAPACKET packet{};
    packet.flags = CUVID_PKT_ENDOFSTREAM;
    send(packet);
}

// Nothing may be thrown through the driver.
int VideoDecoder::guarded(const std::function<int()>& work) {
    if (failure_) return 0;
    try {
        return work();
    } catch (const Failure& f) { failure_ = f; } catch (const std::exception& e) { failure_ = Failure{E_FAIL, e.what()}; }
    return 0;
}

void VideoDecoder::send(CUVIDSOURCEDATAPACKET& packet) {
    const CUresult result = reader_.parse(parser_, &packet);
    if (failure_) throw *std::exchange(failure_, std::nullopt);
    // One damaged picture is no reason to stop, many are.
    errors_ = result ? errors_ + 1 : 0;
    if (errors_ > 30) throw Failure{E_FAIL, "the video data are damaged " + std::to_string((int)result)};
}

// The numbers in front of the units become start codes. If they have four bytes, there is room for that.
void VideoDecoder::startCodes(size_t from) {
    const int bytes = track_.lengthBytes;
    if (bytes != 4) {
        Bytes in(data_.begin() + from, data_.end());
        data_.resize(from);
        for (size_t at = 0; at + bytes <= in.size();) {
            size_t size = 0;
            for (int i = 0; i < bytes; i++) size = size << 8 | in[at++];
            size = std::min(size, in.size() - at);
            if (size && (in[at] >> 1 & 63) < 32) kind_ = in[at] >> 1 & 63;
            data_.insert(data_.end(), {0, 0, 0, 1});
            data_.insert(data_.end(), in.begin() + at, in.begin() + at + size);
            at += size;
        }
        return;
    }
    for (size_t at = from; at + 4 <= data_.size();) {
        uint8_t* p = data_.data() + at;
        const size_t size = size_t(p[0]) << 24 | size_t(p[1]) << 16 | size_t(p[2]) << 8 | p[3];
        // What only fills up comes last and is nothing to the decoder.
        if (at + 4 < data_.size() && (codec_ == cudaVideoCodec_H264 ? (p[4] & 31) == 12 : codec_ == cudaVideoCodec_HEVC && (p[4] >> 1 & 63) == 38)) {
            data_.resize(at);
            break;
        }
        if (at + 4 < data_.size() && (p[4] >> 1 & 63) < 32) kind_ = p[4] >> 1 & 63;
        p[0] = p[1] = p[2] = 0;
        p[3] = 1;
        at += 4 + size;
    }
}

// Called with every description of the video, also with the same one again. Says how many surfaces there are.
int VideoDecoder::begin(const CUVIDEOFORMATEX& all) {
    const CUVIDEOFORMAT& f = all.format;
    const int w = (f.display_area.right - f.display_area.left + 1) & ~1, h = (f.display_area.bottom - f.display_area.top + 1) & ~1;
    if (decoder_) {
        if (w != width_ || h != height_ || f.coded_width != codedWidth_ || f.coded_height != codedHeight_) throw Failure{E_NOTIMPL, "the size of the picture changes"};
        return (int)surfaces_.size();
    }
    const bool deep = f.bit_depth_luma_minus8 > 0;
    const DXGI_FORMAT format = deep ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
    D3D11_VIDEO_DECODER_DESC what{f.codec == cudaVideoCodec_AV1 ? D3D11_DECODER_PROFILE_AV1_VLD_PROFILE0 : f.codec == cudaVideoCodec_H264 ? D3D11_DECODER_PROFILE_H264_VLD_NOFGT : deep ? D3D11_DECODER_PROFILE_HEVC_VLD_MAIN10 : D3D11_DECODER_PROFILE_HEVC_VLD_MAIN,
                                  f.coded_width, f.coded_height, format};
    D3D11_VIDEO_DECODER_CONFIG how{};
    UINT ways = 0;
    if (f.chroma_format == cudaVideoChromaFormat_420 && f.bit_depth_chroma_minus8 == f.bit_depth_luma_minus8 && f.bit_depth_luma_minus8 <= 2 && FAILED(video_->GetVideoDecoderConfigCount(&what, &ways))) ways = 0;
    // The card is to read the data itself, told no more than where the slices begin.
    const UINT raw = f.codec == cudaVideoCodec_H264 ? 2 : 1;
    for (UINT i = 0; i < ways && how.ConfigBitstreamRaw != raw; i++) if (FAILED(video_->GetVideoDecoderConfig(&what, i, &how))) how = {};
    if (how.ConfigBitstreamRaw != raw) throw Failure{E_NOTIMPL, "the card cannot decode this"};
    check(video_->CreateVideoDecoder(&what, &how, &decoder_), "the decoder");

    // The blocks of the newer formats reach over the edge of the picture.
    const UINT block = f.codec == cudaVideoCodec_H264 ? 16 : 128, count = f.min_num_decode_surfaces + 2u;
    D3D11_TEXTURE2D_DESC desc{(f.coded_width + block - 1) / block * block, (f.coded_height + block - 1) / block * block, 1, count, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    check(device_->CreateTexture2D(&desc, nullptr, &texture_), "surfaces for the decoder");
    surfaces_.resize(count);
    place_.assign(count, 0);
    for (UINT i = 0; i < count; i++) {
        D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC target{what.Guid, D3D11_VDOV_DIMENSION_TEXTURE2D};
        target.Texture2D.ArraySlice = i;
        check(video_->CreateVideoDecoderOutputView(texture_.Get(), &target, &surfaces_[i].target), "surfaces for the decoder");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{deep ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM, D3D11_SRV_DIMENSION_TEXTURE2DARRAY};
        view.Texture2DArray = {0, 1, i, 1};
        check(device_->CreateShaderResourceView(texture_.Get(), &view, &surfaces_[i].luma), "surfaces for the decoder");
        view.Format = deep ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
        check(device_->CreateShaderResourceView(texture_.Get(), &view, &surfaces_[i].chroma), "surfaces for the decoder");
    }
    D3D11_TEXTURE2D_DESC corner = desc;
    corner.Width = corner.Height = 2;
    corner.ArraySize = 1;
    corner.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    check(device_->CreateTexture2D(&corner, nullptr, &corner_), "surfaces for the decoder");
    const D3D11_QUERY_DESC question{D3D11_QUERY_EVENT, 0};
    for (auto& mark : marks_) check(device_->CreateQuery(&question, &mark.query), "surfaces for the decoder");
    width_ = w;
    height_ = h;
    codedWidth_ = f.coded_width;
    codedHeight_ = f.coded_height;
    if (f.codec == cudaVideoCodec_AV1 && f.seqhdr_data_length >= 8) sequenceWidth_ = all.av1.max_width, sequenceHeight_ = all.av1.max_height;

    const int curve = f.video_signal_description.transfer_characteristics;
    bright_ = curve == 16 || curve == 18;
    // Recordings of this program say what they consist of. What others leave out follows from the size.
    const int said = f.video_signal_description.matrix_coefficients;
    const bool full = f.video_signal_description.video_full_range_flag, old = said == 5 || said == 6 || (said != 1 && said != 9 && said != 10 && h < 720), wide = said == 9 || said == 10;
    const float kr = old ? 0.299f : wide ? 0.2627f : 0.2126f, kb = old ? 0.114f : wide ? 0.0593f : 0.0722f, kg = 1 - kr - kb;
    // What the shader reads, times this, is the number in the file. The ten bits lie at the upper end of sixteen.
    const float unit = deep ? 65535 / 64.f : 255.f, step = deep ? 4.f : 1.f, top = deep ? 1023.f : 255.f;
    const float y = unit / (full ? top : 219 * step), black = full ? 0 : -16 / 219.f, c = unit / (full ? top : 224 * step), middle = full ? -128 * step / top : -128 / 224.f;
    const float rv = 2 * (1 - kr), bu = 2 * (1 - kb), gu = -bu * kb / kg, gv = -rv * kr / kg, x = (float)f.display_area.left, z = (float)f.display_area.top;
    look_ = {{y, 0, c * rv, black + middle * rv}, {y, c * gu, c * gv, black + middle * (gu + gv)}, {y, c * bu, 0, black + middle * bu}, {x, z}, {(float)desc.Width, (float)desc.Height}, {x + w - 1, z + h - 1}, {}};
    return (int)count;
}

bool VideoDecoder::put(D3D11_VIDEO_DECODER_BUFFER_TYPE type, const void* data, size_t size, size_t padded) {
    void* to = nullptr;
    UINT room = 0;
    if (FAILED(context_->GetDecoderBuffer(decoder_.Get(), type, &room, &to))) return false;
    padded = std::max(size, padded);
    const bool fits = padded <= room;
    if (fits) {
        memcpy(to, data, size);
        memset((uint8_t*)to + size, 0, padded - size);
        D3D11_VIDEO_DECODER_BUFFER_DESC part{};
        part.BufferType = type;
        part.DataSize = (UINT)padded;
        parts_.push_back(part);
    } else logLine("decoder: %zu bytes do not fit into %u", padded, room);
    return SUCCEEDED(context_->ReleaseDecoderBuffer(decoder_.Get(), type)) && fits;
}

// Waits until only a few pictures are left to be made.
void VideoDecoder::keepPace() {
    auto& mark = marks_[pictures_ % std::size(marks_)];
    if (last_ >= 0) {
        // Asked directly, the card only speaks of what it draws. A corner of the picture can be copied when the picture is there.
        auto& newest = marks_[(pictures_ + std::size(marks_) - 1) % std::size(marks_)];
        const D3D11_BOX corner{0, 0, 0, 2, 2, 1};
        drawing_->CopySubresourceRegion(corner_.Get(), 0, 0, 0, 0, texture_.Get(), last_, &corner);
        drawing_->End(newest.query.Get());
        newest.set = true;
    }
    if (!std::exchange(mark.set, false)) return;
    BOOL over = FALSE;
    for (const Ticks begin = now(); drawing_->GetData(mark.query.Get(), &over, sizeof over, 0) == S_FALSE && now() - begin < kSecond;) alarm_.sleepUntil(now() + kMs / 4);
}

int VideoDecoder::decode(const CUVIDPICPARAMS& p) {
    // Films with noise have two surfaces for each picture. The one without it is the one that others refer to.
    const int count = (int)surfaces_.size(), index = codec_ == cudaVideoCodec_AV1 ? p.CodecSpecific.av1.decodePicIdx : p.CurrPicIdx;
    if (!decoder_ || index < 0 || index >= count || p.CurrPicIdx < 0 || p.CurrPicIdx >= count || !p.nNumSlices) return 0;
    place_[p.CurrPicIdx] = index;
    keepPace();
    pictures_++;
    last_ = index;
    HRESULT hr;
    const Ticks begin = now();
    while ((hr = context_->DecoderBeginFrame(decoder_.Get(), surfaces_[index].target.Get(), 0, nullptr)) == E_PENDING || hr == DXGI_ERROR_WAS_STILL_DRAWING || hr == 0x8876021C) {
        if (now() - begin > kSecond) break;
        alarm_.sleepUntil(now() + kMs / 2);  // the card is busy
    }
    if (FAILED(hr)) return 0;
    parts_.clear();
    bool good = true;
    // Where the slices or tiles lie. The last one reaches to the end, which has to be a multiple of 128.
    const size_t size = p.nBitstreamDataLen, padded = (size + 127) / 128 * 128;
    static_assert(sizeof(DXVA_Slice_H264_Short) == sizeof(DXVA_Slice_HEVC_Short));
    std::vector<DXVA_Slice_HEVC_Short> slices;
    std::vector<DXVA_Tile_AV1> tiles;
    if (codec_ != cudaVideoCodec_AV1) {
        for (unsigned i = 0; i < p.nNumSlices; i++) {
            const unsigned from = p.pSliceDataOffsets[i], to = i + 1 < p.nNumSlices ? p.pSliceDataOffsets[i + 1] : (unsigned)padded;
            slices.push_back({from, to - from, 0});
        }
    } else {
        const unsigned columns = std::max(1u, (unsigned)p.CodecSpecific.av1.num_tile_cols);
        for (unsigned i = 0; i < p.nNumSlices; i++) {
            DXVA_Tile_AV1 tile{};
            tile.DataOffset = p.pSliceDataOffsets[2 * i];
            tile.DataSize = p.pSliceDataOffsets[2 * i + 1] - tile.DataOffset;
            tile.row = USHORT(i / columns);
            tile.column = USHORT(i % columns);
            tile.anchor_frame = 0xFF;
            tiles.push_back(tile);
        }
    }
    // StatusReportFeedbackNumber stays 0. Nobody asks for the reports, and with AV1 the driver breaks down at the 25th.
    switch (codec_) {
        case cudaVideoCodec_H264: {
            const auto d = describeH264(p);
            const auto weights = weightsH264(p.CodecSpecific.h264);
            good = put(D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS, &d, sizeof d) && put(D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX, &weights, sizeof weights);
            break;
        }
        case cudaVideoCodec_HEVC: {
            const auto d = describeHevc(p, count);
            good = put(D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS, &d, sizeof d);
            if (good && d.scaling_list_enabled_flag) {
                const auto weights = weightsHevc(p.CodecSpecific.hevc);
                good = put(D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX, &weights, sizeof weights);
            }
            break;
        }
        default: {
            const auto d = describeAv1(p, index, sequenceWidth_, sequenceHeight_);
            good = put(D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS, &d, sizeof d);
        }
    }
    good = good && put(D3D11_VIDEO_DECODER_BUFFER_BITSTREAM, p.pBitstreamData, size, padded) &&
           (tiles.empty() ? put(D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL, slices.data(), slices.size() * sizeof slices[0]) : put(D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL, tiles.data(), tiles.size() * sizeof tiles[0]));
    if (codec_ == cudaVideoCodec_H264)
        for (auto& part : parts_)
            if (part.BufferType == D3D11_VIDEO_DECODER_BUFFER_BITSTREAM || part.BufferType == D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL) part.NumMBsInBuffer = UINT(p.PicWidthInMbs * p.FrameHeightInMbs / (p.field_pic_flag ? 2 : 1));
    good = good && SUCCEEDED(context_->SubmitDecoderBuffers(decoder_.Get(), (UINT)parts_.size(), parts_.data()));
    return SUCCEEDED(context_->DecoderEndFrame(decoder_.Get())) && good;
}

int VideoDecoder::show(const CUVIDPARSERDISPINFO* shown) {
    if (!shown || !decoder_ || shown->picture_index < 0 || shown->picture_index >= (int)surfaces_.size()) return 1;
    size_t number = (size_t)shown->timestamp;
    if (number >= track_.pieces.size()) return 1;
    if (!order_.empty()) number = order_[number];
    if (!wanted(number)) return 1;
    shown_ = &surfaces_[place_[shown->picture_index]];
    made(number);
    return 1;
}
