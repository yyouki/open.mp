//! Windows x86 SA-MP network/download and native vehicle adapter.
//!
//! The guarded GTA SA 1.0 US x86 game-thread path registers vehicle model-info,
//! loads verified TXD/DFF assets, attaches clumps, and applies class-specific
//! model swaps to queued vehicles. Runtime rendering/collision behaviour still
//! requires validation inside the actual game process.

#[cfg(not(all(windows, target_arch = "x86")))]
compile_error!("custom-vehicle-windows supports only 32-bit Windows x86 targets");

use samp_client_sdk::{
    Samp, SampClientSdkClientVersion, SampClientSdkDirection, SampClientSdkHookAction,
    Subscription,
};
use modkit_abi::{GameContextTokenV1, SubscriptionId, GTA_POOL_VEHICLE_V1};
use modkit_sdk::{Core, GameContext, GtaSaService, Host, SampPoolService, ServiceError};
use std::{
    collections::VecDeque,
    ffi::c_void,
    fs::{self, File, OpenOptions},
    io::{Read, Write},
    os::windows::ffi::OsStrExt,
    path::{Path, PathBuf},
    ptr,
    slice,
    sync::{
        Arc, Condvar, Mutex, Weak,
        atomic::{AtomicBool, AtomicI32, AtomicPtr, AtomicU32, AtomicUsize, Ordering},
        mpsc::{self, Receiver, RecvTimeoutError, Sender},
    },
    thread::{self, JoinHandle},
    time::Duration,
};
use windows_sys::Win32::{
    Foundation::{HINSTANCE, TRUE},
    System::{
        LibraryLoader::{DisableThreadLibraryCalls, GetModuleHandleA, LoadLibraryW},
        SystemServices::{DLL_PROCESS_ATTACH, DLL_PROCESS_DETACH},
    },
};

// The SDK host is embedded into this ASI and extracted to the user's app-data cache.
// Its module name must remain samp_client_sdk.asi because the pinned SDK resolver uses it.
static EMBEDDED_SDK_HOST: &[u8] = include_bytes!(env!("CUSTOM_VEHICLE_HOST_DLL_PATH"));
static SDK_HOST_LOAD_LOCK: Mutex<()> = Mutex::new(());
static SDK_HOST_MODULE: AtomicPtr<c_void> = AtomicPtr::new(ptr::null_mut());
use windows_sys::core::BOOL;

const RPC_REQUEST_DFF: u8 = 223;
const RPC_REQUEST_TXD: u8 = 224;
const RPC_FINISH_DOWNLOAD: u8 = 226;
const RPC_WORLD_VEHICLE_ADD: u8 = 164;
const RPC_WORLD_VEHICLE_REMOVE: u8 = 165;
const RPC_CLIENT_SUPPORTS_VEHICLES: u8 = 221;
const RPC_INIT_GAME: u8 = 139;
const STREAM_IN_VEHICLE_BITS: usize = 63 * 8;
const MAX_SAMP_VEHICLE_POOL_SIZE: u16 = 2_000;
const MIN_CUSTOM_VEHICLE_MODEL_ID: i32 = 30_001;
const MAX_CUSTOM_VEHICLE_MODEL_ID: i32 = 32_767;
const NATIVE_TXD_SLOT_RETIRING: i32 = -9;

// SA-MP's RakNet fork packet identifiers (from its bundled PacketEnumerations.h).
const PACKET_CONNECTION_ATTEMPT_FAILED: u8 = 29;
const PACKET_NO_FREE_INCOMING_CONNECTIONS: u8 = 31;
const PACKET_DISCONNECTION_NOTIFICATION: u8 = 32;
const PACKET_CONNECTION_LOST: u8 = 33;
const PACKET_CONNECTION_BANNED: u8 = 36;
const PACKET_INVALID_PASSWORD: u8 = 37;

const BRIDGE_ABI_VERSION: u32 = 1;
const MAX_RPC_BYTES: usize = 1024 * 1024;
const MAX_ASSET_BYTES: usize = 512 * 1024 * 1024;
const MAX_PENDING_TXD_LOADS: usize = 4;
const MAX_PENDING_TXD_LOAD_BYTES: usize = MAX_ASSET_BYTES;
const ASSET_TYPE_DFF: u8 = 1;
const ASSET_TYPE_TXD: u8 = 2;

const NATIVE_MODEL_STAGE_MODEL_INFO_CREATED: u8 = 1;

const NATIVE_ASSET_LOAD_FAILED: i32 = 0;
const NATIVE_ASSET_LOAD_PENDING: i32 = 1;
const NATIVE_ASSET_LOAD_READY: i32 = 2;
const NATIVE_ATTACH_FAILED: i32 = 0;
const NATIVE_ATTACH_READY: i32 = 1;
const NATIVE_ATTACH_PENDING: i32 = 2;

const NATIVE_MODEL_BACKEND_RELEASED: i32 = 4;
const NATIVE_MODEL_BACKEND_NOT_FOUND: i32 = 0;
const NATIVE_MODEL_BACKEND_INVALID_REQUEST: i32 = -1;
const NATIVE_MODEL_BACKEND_REPLACEMENT_REQUIRED: i32 = -5;
const NATIVE_MODEL_BACKEND_RETIRING: i32 = -4;
const NATIVE_MODEL_BACKEND_IN_USE: i32 = -9;
const NATIVE_MODEL_BACKEND_CLEANUP_PENDING: i32 = -10;

const DOWNLOAD_ATTEMPTS: usize = 3;
const RETRY_DELAYS: [Duration; DOWNLOAD_ATTEMPTS] = [
    Duration::from_millis(500),
    Duration::from_secs(1),
    Duration::from_secs(2),
];

#[repr(C)]
struct CustomVehicleAdapter {
    _private: [u8; 0],
}

#[repr(C)]
struct CustomVehiclePendingVehicleQueue {
    _private: [u8; 0],
}

#[repr(C)]
struct CustomVehicleNativeTxdSlotRegistry {
    _private: [u8; 0],
}

#[repr(C)]
struct CustomVehicleNativeVehicleModelBackend {
    _private: [u8; 0],
}

type NativeModelSlotVacancyCallback =
    unsafe extern "C" fn(user_data: *mut c_void, native_model_slot: i32) -> i32;
type NativeModelCreateCallback = unsafe extern "C" fn(
    user_data: *mut c_void,
    native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
) -> i32;
type NativeModelLoadCallback = unsafe extern "C" fn(
    user_data: *mut c_void,
    native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
) -> i32;
type NativeModelAttachCallback = unsafe extern "C" fn(
    user_data: *mut c_void,
    native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
) -> i32;
type NativeModelDestroyCallback = unsafe extern "C" fn(
    user_data: *mut c_void,
    native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
    completed_stage: u8,
) -> i32;

#[repr(C)]
struct CustomVehicleNativeVehicleModelCallbacksV1 {
    struct_size: u32,
    abi_version: u32,
    user_data: *mut c_void,
    is_slot_vacant: Option<NativeModelSlotVacancyCallback>,
    create_model_info: Option<NativeModelCreateCallback>,
    request_or_poll_vehicle_assets: Option<NativeModelLoadCallback>,
    attach_vehicle_clump: Option<NativeModelAttachCallback>,
    destroy_model: Option<NativeModelDestroyCallback>,
}

type NativeTxdSlotAllocateCallback =
    unsafe extern "C" fn(user_data: *mut c_void, txd_pool_slot: *mut i32) -> i32;
type NativeTxdSlotRollbackCallback =
    unsafe extern "C" fn(user_data: *mut c_void, txd_pool_slot: i32);
type NativeTxdSlotVacancyCallback =
    unsafe extern "C" fn(user_data: *mut c_void, txd_pool_slot: i32) -> i32;

#[repr(C)]
struct CustomVehicleCallbacksV1 {
    struct_size: u32,
    abi_version: u32,
    user_data: *mut c_void,
    send_rpc: Option<
        unsafe extern "C" fn(
            user_data: *mut c_void,
            rpc_id: u8,
            payload: *const u8,
            payload_size: usize,
        ) -> i32,
    >,
    begin_download: Option<
        unsafe extern "C" fn(
            user_data: *mut c_void,
            asset_type: u8,
            checksum: u32,
            expected_size: u32,
            url: *const u8,
            url_size: usize,
        ) -> i32,
    >,
}

/// Stable C-compatible copy of a registered custom vehicle model manifest record.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct CustomVehicleModelRequestV1 {
    pub pool_id: u32,
    pub model_count: u32,
    pub model_type: u8,
    pub virtual_world: i32,
    pub base_id: i32,
    pub new_id: i32,
    pub dff_checksum: u32,
    pub txd_checksum: u32,
    pub dff_size: u32,
    pub txd_size: u32,
    pub time_on: u8,
    pub time_off: u8,
}

const _: [(); 44] = [(); std::mem::size_of::<CustomVehicleModelRequestV1>()];
const _: [(); 8] = [(); std::mem::offset_of!(CustomVehicleModelRequestV1, model_type)];
const _: [(); 12] = [(); std::mem::offset_of!(CustomVehicleModelRequestV1, virtual_world)];
const _: [(); 24] = [(); std::mem::offset_of!(CustomVehicleModelRequestV1, dff_checksum)];
const _: [(); 40] = [(); std::mem::offset_of!(CustomVehicleModelRequestV1, time_on)];

/// C-compatible decoded payload for server RPC 164.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct CustomVehicleStreamInVehicleV1 {
    pub vehicle_id: u16,
    pub custom_model_id: i32,
    pub base_model_id: i32,
    pub position: [f32; 3],
    pub angle: f32,
    pub colour1: u8,
    pub colour2: u8,
    pub health: f32,
    pub interior: u8,
    pub door_damage: u32,
    pub panel_damage: u32,
    pub light_damage: u8,
    pub tyre_damage: u8,
    pub siren: u8,
    pub mods: [u8; 14],
    pub paintjob: u8,
    pub body_colour1: i32,
    pub body_colour2: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct CustomVehicleVehicleModelBindingV1 {
    vehicle_id: u16,
    reserved: u16,
    custom_model_id: i32,
    native_model_slot: i32,
    reserved2: u32,
    generation: u64,
}

// Keep this ABI in lock-step with custom_vehicle_vehicle_model_binding_v1 in bridge.h.
const _: [(); 24] = [(); std::mem::size_of::<CustomVehicleVehicleModelBindingV1>()];
const _: [(); 4] = [(); std::mem::offset_of!(CustomVehicleVehicleModelBindingV1, custom_model_id)];
const _: [(); 16] = [(); std::mem::offset_of!(CustomVehicleVehicleModelBindingV1, generation)];

// Keep this ABI in lock-step with custom_vehicle_stream_in_vehicle_v1 in bridge.h.
const _: [(); 76] = [(); std::mem::size_of::<CustomVehicleStreamInVehicleV1>()];
const _: [(); 12] = [(); std::mem::offset_of!(CustomVehicleStreamInVehicleV1, position)];
const _: [(); 68] = [(); std::mem::offset_of!(CustomVehicleStreamInVehicleV1, body_colour1)];

unsafe extern "C" {
    fn custom_vehicle_adapter_create(
        callbacks: *const CustomVehicleCallbacksV1,
    ) -> *mut CustomVehicleAdapter;
    fn custom_vehicle_adapter_destroy(adapter: *mut CustomVehicleAdapter);
    fn custom_vehicle_adapter_begin_connection(adapter: *mut CustomVehicleAdapter) -> i32;
    fn custom_vehicle_adapter_end_connection(adapter: *mut CustomVehicleAdapter);
    fn custom_vehicle_adapter_handle_server_rpc(
        adapter: *mut CustomVehicleAdapter,
        rpc_id: u8,
        payload: *const u8,
        payload_size: usize,
    ) -> i32;
    fn custom_vehicle_adapter_complete_asset(
        adapter: *mut CustomVehicleAdapter,
        asset_type: u8,
        checksum: u32,
        data: *const u8,
        data_size: usize,
    ) -> i32;
    fn custom_vehicle_adapter_retry_active_asset(adapter: *mut CustomVehicleAdapter) -> i32;
    fn custom_vehicle_adapter_model_count(adapter: *const CustomVehicleAdapter) -> usize;
    fn custom_vehicle_adapter_copy_model(
        adapter: *const CustomVehicleAdapter,
        index: usize,
        output: *mut CustomVehicleModelRequestV1,
    ) -> i32;
    fn custom_vehicle_adapter_is_model_ready(
        adapter: *const CustomVehicleAdapter,
        custom_model_id: i32,
    ) -> i32;
    fn custom_vehicle_adapter_decode_stream_in_vehicle(
        adapter: *const CustomVehicleAdapter,
        payload: *const u8,
        payload_size: usize,
        output: *mut CustomVehicleStreamInVehicleV1,
    ) -> i32;
    fn custom_vehicle_adapter_rewrite_stream_in_vehicle(
        adapter: *const CustomVehicleAdapter,
        payload: *const u8,
        payload_size: usize,
        output: *mut u8,
        output_capacity: usize,
        output_size: *mut usize,
        custom_model_id: *mut i32,
        base_model_id: *mut i32,
    ) -> i32;

    fn custom_vehicle_windows_native_read_vehicle_model_id(
        gta_vehicle_handle: i32,
        output_model_id: *mut i32,
    ) -> i32;
    fn custom_vehicle_windows_native_preflight_vehicle_model_swap(
        gta_vehicle_handle: i32,
        expected_base_model_id: i32,
        custom_model_id: i32,
        native_model_slot: i32,
        output_entity_vtable: *mut u32,
        output_set_model_index_address: *mut u32,
        output_delete_rw_object_address: *mut u32,
        output_vehicle_type: *mut i32,
        output_dispatch_family: *mut u8,
    ) -> i32;
    fn custom_vehicle_windows_native_set_vehicle_model_index(
        gta_vehicle_handle: i32,
        expected_base_model_id: i32,
        custom_model_id: i32,
        native_model_slot: i32,
    ) -> i32;
    fn custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot: i32) -> i32;
    fn custom_vehicle_windows_native_is_model_info_slot_vacant(native_model_slot: i32) -> i32;
    fn custom_vehicle_windows_native_create_vehicle_model_info(
        custom_model_id: i32,
        native_model_slot: i32,
        base_model_id: i32,
    ) -> i32;
    fn custom_vehicle_windows_native_destroy_vehicle_model_info(
        custom_model_id: i32,
        native_model_slot: i32,
    ) -> i32;
    fn custom_vehicle_windows_native_get_vehicle_structure_pool_status(
        output_capacity: *mut i32,
        output_free_slots: *mut i32,
    ) -> i32;
    fn custom_vehicle_windows_native_load_vehicle_dff_from_memory(
        custom_model_id: i32,
        native_model_slot: i32,
        dff_bytes: *const u8,
        dff_size: usize,
    ) -> i32;
    fn custom_vehicle_windows_native_unload_vehicle_dff(
        custom_model_id: i32,
        native_model_slot: i32,
    ) -> i32;

    fn custom_vehicle_windows_native_allocate_txd_slot(
        custom_model_id: i32,
        output_txd_pool_slot: *mut i32,
    ) -> i32;
    fn custom_vehicle_windows_native_rollback_empty_txd_slot(txd_pool_slot: i32) -> i32;
    fn custom_vehicle_windows_native_load_txd_from_memory(
        custom_model_id: i32,
        txd_bytes: *const u8,
        txd_size: usize,
    ) -> i32;
    fn custom_vehicle_windows_native_abort_txd_memory_load(custom_model_id: i32) -> i32;
    fn custom_vehicle_windows_native_finalize_released_txd_slot(custom_model_id: i32) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_create(
        first_slot: i32,
        last_slot: i32,
    ) -> *mut CustomVehicleNativeVehicleModelBackend;
    fn custom_vehicle_native_vehicle_model_backend_destroy(
        backend: *mut CustomVehicleNativeVehicleModelBackend,
    ) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_size(
        backend: *const CustomVehicleNativeVehicleModelBackend,
    ) -> usize;
    fn custom_vehicle_native_vehicle_model_backend_activate(
        backend: *mut CustomVehicleNativeVehicleModelBackend,
        model: *const CustomVehicleModelRequestV1,
        assets_ready: i32,
        callbacks: *const CustomVehicleNativeVehicleModelCallbacksV1,
        native_model_slot: *mut i32,
    ) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_retire(
        backend: *mut CustomVehicleNativeVehicleModelBackend,
        custom_model_id: i32,
        callbacks: *const CustomVehicleNativeVehicleModelCallbacksV1,
    ) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_find(
        backend: *const CustomVehicleNativeVehicleModelBackend,
        custom_model_id: i32,
        native_model_slot: *mut i32,
    ) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_is_active(
        backend: *const CustomVehicleNativeVehicleModelBackend,
        custom_model_id: i32,
    ) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_bind_vehicle(
        backend: *mut CustomVehicleNativeVehicleModelBackend,
        vehicle_id: u16,
        custom_model_id: i32,
        output: *mut CustomVehicleVehicleModelBindingV1,
    ) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_find_vehicle_binding(
        backend: *const CustomVehicleNativeVehicleModelBackend,
        vehicle_id: u16,
        output: *mut CustomVehicleVehicleModelBindingV1,
    ) -> i32;
    fn custom_vehicle_native_vehicle_model_backend_release_vehicle_binding(
        backend: *mut CustomVehicleNativeVehicleModelBackend,
        binding: *const CustomVehicleVehicleModelBindingV1,
    ) -> i32;

    fn custom_vehicle_native_txd_slot_registry_create(
        first_slot: i32,
        last_slot: i32,
    ) -> *mut CustomVehicleNativeTxdSlotRegistry;
    fn custom_vehicle_native_txd_slot_registry_destroy(
        registry: *mut CustomVehicleNativeTxdSlotRegistry,
    ) -> i32;
    fn custom_vehicle_native_txd_slot_registry_size(
        registry: *const CustomVehicleNativeTxdSlotRegistry,
    ) -> usize;
    fn custom_vehicle_native_txd_slot_registry_reserve(
        registry: *mut CustomVehicleNativeTxdSlotRegistry,
        custom_model_id: i32,
        allocate_slot: Option<NativeTxdSlotAllocateCallback>,
        rollback_slot: Option<NativeTxdSlotRollbackCallback>,
        user_data: *mut c_void,
        txd_pool_slot: *mut i32,
        txd_resource_id: *mut i32,
    ) -> i32;
    fn custom_vehicle_native_txd_slot_registry_find(
        registry: *const CustomVehicleNativeTxdSlotRegistry,
        custom_model_id: i32,
        txd_pool_slot: *mut i32,
        txd_resource_id: *mut i32,
    ) -> i32;
    fn custom_vehicle_native_txd_slot_registry_retire(
        registry: *mut CustomVehicleNativeTxdSlotRegistry,
        custom_model_id: i32,
    ) -> i32;
    fn custom_vehicle_native_txd_slot_registry_release(
        registry: *mut CustomVehicleNativeTxdSlotRegistry,
        custom_model_id: i32,
        expected_txd_pool_slot: i32,
        is_slot_vacant: Option<NativeTxdSlotVacancyCallback>,
        user_data: *mut c_void,
    ) -> i32;

    fn custom_vehicle_pending_vehicle_queue_create() -> *mut CustomVehiclePendingVehicleQueue;
    fn custom_vehicle_pending_vehicle_queue_destroy(
        queue: *mut CustomVehiclePendingVehicleQueue,
    ) -> i32;
    fn custom_vehicle_pending_vehicle_queue_size(
        queue: *const CustomVehiclePendingVehicleQueue,
    ) -> usize;
    fn custom_vehicle_pending_vehicle_queue_peek(
        queue: *const CustomVehiclePendingVehicleQueue,
        output: *mut CustomVehicleStreamInVehicleV1,
    ) -> i32;
    fn custom_vehicle_pending_vehicle_queue_enqueue(
        queue: *mut CustomVehiclePendingVehicleQueue,
        request: *const CustomVehicleStreamInVehicleV1,
    ) -> i32;
    fn custom_vehicle_pending_vehicle_queue_pop(
        queue: *mut CustomVehiclePendingVehicleQueue,
        output: *mut CustomVehicleStreamInVehicleV1,
    ) -> i32;
    fn custom_vehicle_pending_vehicle_queue_cancel(
        queue: *mut CustomVehiclePendingVehicleQueue,
        vehicle_id: u16,
    ) -> i32;
    fn custom_vehicle_pending_vehicle_queue_clear(
        queue: *mut CustomVehiclePendingVehicleQueue,
    );
}

struct OutgoingRpc {
    id: u8,
    payload: Vec<u8>,
}

struct DownloadJob {
    asset_type: u8,
    checksum: u32,
    expected_size: u32,
    connection_generation: u32,
    url: String,
}

enum WorkerMessage<T> {
    Job(T),
    Shutdown,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
enum ConnectionEvent {
    GameInitialized,
    Disconnected,
}

fn supports_network_version(version: SampClientSdkClientVersion) -> bool {
    matches!(
        version,
        SampClientSdkClientVersion::R1
            | SampClientSdkClientVersion::R2
            | SampClientSdkClientVersion::R3_1
            | SampClientSdkClientVersion::R4_2
            | SampClientSdkClientVersion::R5_1
            | SampClientSdkClientVersion::Dl
    )
}

fn is_expected_base_vehicle_model(actual_model_id: i32, expected_base_model_id: i32) -> bool {
    (400..=611).contains(&expected_base_model_id) && actual_model_id == expected_base_model_id
}

fn is_valid_txd_pool_slot(slot: i32) -> bool {
    (0..5000).contains(&slot)
}

fn normalize_native_txd_slot_vacancy(status: i32) -> i32 {
    if status == 1 {
        1
    } else {
        0
    }
}

fn has_native_game_state(version: SampClientSdkClientVersion) -> bool {
    matches!(
        version,
        SampClientSdkClientVersion::R1
            | SampClientSdkClientVersion::R3_1
            | SampClientSdkClientVersion::R5_1
            | SampClientSdkClientVersion::Dl
    )
}

fn is_connection_termination_packet(packet_id: u8) -> bool {
    matches!(
        packet_id,
        PACKET_CONNECTION_ATTEMPT_FAILED
            | PACKET_NO_FREE_INCOMING_CONNECTIONS
            | PACKET_DISCONNECTION_NOTIFICATION
            | PACKET_CONNECTION_LOST
            | PACKET_CONNECTION_BANNED
            | PACKET_INVALID_PASSWORD
    )
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
enum TxdSlotOperationKind {
    Allocate,
    Release,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
struct TxdSlotOperationRequest {
    kind: TxdSlotOperationKind,
    custom_model_id: i32,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
struct TxdSlotOperationResult {
    kind: TxdSlotOperationKind,
    custom_model_id: i32,
    status: i32,
    txd_pool_slot: i32,
    txd_resource_id: i32,
}

#[derive(Default)]
struct TxdSlotOperationState {
    request: Option<TxdSlotOperationRequest>,
    processing: bool,
    result: Option<TxdSlotOperationResult>,
}

impl TxdSlotOperationState {
    fn enqueue(&mut self, request: TxdSlotOperationRequest) -> bool {
        if self.request.is_some() || self.processing {
            return false;
        }
        self.result = None;
        self.request = Some(request);
        true
    }

    fn take(&mut self) -> Option<TxdSlotOperationRequest> {
        if self.processing {
            return None;
        }
        let request = self.request.take()?;
        self.processing = true;
        Some(request)
    }

    fn complete(&mut self, result: TxdSlotOperationResult) {
        self.result = Some(result);
        self.processing = false;
    }

    fn has_pending_work(&self) -> bool {
        self.request.is_some() || self.processing
    }
}

#[repr(C)]
struct NativeTxdSlotCallbackContext {
    custom_model_id: i32,
}

struct PendingTxdLoadRequest {
    checksum: u32,
    expected_size: u32,
    connection_generation: u32,
    bytes: Arc<Vec<u8>>,
    model_ids: VecDeque<i32>,
    loaded_model_ids: Vec<i32>,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
struct TxdLoadOperationResult {
    checksum: u32,
    custom_model_id: i32,
    status: i32,
    txd_pool_slot: i32,
    txd_resource_id: i32,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
struct PendingTxdCleanup {
    custom_model_id: i32,
    native_teardown_complete: bool,
}

#[derive(Default)]
struct TxdLoadQueueState {
    requests: VecDeque<PendingTxdLoadRequest>,
    cleanup_requests: VecDeque<PendingTxdCleanup>,
    loaded_models: Vec<i32>,
    processing: bool,
    active_checksum: Option<(u32, u32)>,
    buffered_bytes: usize,
    result: Option<TxdLoadOperationResult>,
}

impl TxdLoadQueueState {
    fn contains_checksum(&self, checksum: u32, connection_generation: u32) -> bool {
        self.active_checksum == Some((checksum, connection_generation))
            || self.requests.iter().any(|request| {
                request.checksum == checksum
                    && request.connection_generation == connection_generation
            })
    }

    fn has_capacity_for(&self, byte_count: usize) -> bool {
        self.requests.len() + (if self.processing { 1 } else { 0 }) < MAX_PENDING_TXD_LOADS
            && self
                .buffered_bytes
                .checked_add(byte_count)
                .is_some_and(|total| total <= MAX_PENDING_TXD_LOAD_BYTES)
    }

    fn enqueue(&mut self, request: PendingTxdLoadRequest) {
        self.buffered_bytes = self.buffered_bytes.saturating_add(request.bytes.len());
        self.requests.push_back(request);
    }

    fn take(&mut self) -> Option<PendingTxdLoadRequest> {
        if self.processing {
            return None;
        }
        let request = self.requests.pop_front()?;
        self.processing = true;
        self.active_checksum = Some((request.checksum, request.connection_generation));
        Some(request)
    }

    fn allow_next_transfer(&mut self) {
        // Keep processing=true for buffer accounting, but stop deduplicating
        // the just-completed checksum before the server can enqueue a replay.
        self.active_checksum = None;
    }

    fn finish(
        &mut self,
        request: PendingTxdLoadRequest,
        requeue: bool,
        result: TxdLoadOperationResult,
    ) {
        self.processing = false;
        self.active_checksum = None;
        if requeue {
            self.requests.push_front(request);
        } else {
            self.buffered_bytes = self.buffered_bytes.saturating_sub(request.bytes.len());
        }
        self.result = Some(result);
    }

    fn pending_count(&self) -> usize {
        self.requests.len() + (if self.processing { 1 } else { 0 })
    }

    fn has_pending_work(&self) -> bool {
        self.pending_count() != 0 || !self.cleanup_requests.is_empty()
    }

    fn record_loaded_models(&mut self, model_ids: &[i32]) {
        for model_id in model_ids.iter().copied() {
            if !self.loaded_models.contains(&model_id) {
                self.loaded_models.push(model_id);
            }
        }
    }

    fn queue_cleanup(&mut self, model_id: i32, native_teardown_complete: bool) {
        if let Some(existing) = self
            .cleanup_requests
            .iter_mut()
            .find(|request| request.custom_model_id == model_id)
        {
            existing.native_teardown_complete |= native_teardown_complete;
            return;
        }
        self.cleanup_requests.push_back(PendingTxdCleanup {
            custom_model_id: model_id,
            native_teardown_complete,
        });
    }

    fn take_cleanup(&mut self) -> Option<PendingTxdCleanup> {
        self.cleanup_requests.pop_front()
    }

    fn requeue_cleanup(&mut self, request: PendingTxdCleanup) {
        self.queue_cleanup(request.custom_model_id, request.native_teardown_complete);
    }

    fn clear_waiting_for_lifecycle(&mut self) {
        let waiting_bytes = self
            .requests
            .iter()
            .map(|request| request.bytes.len())
            .sum::<usize>();
        let mut partial_ids = self
            .requests
            .iter()
            .flat_map(|request| request.loaded_model_ids.iter().copied())
            .collect::<Vec<_>>();

        // Include fully loaded models too. Disconnect can race between TXD
        // completion and the lifecycle tick that registers the manifest ID.
        // Preserve partial-transfer cleanup order, then append resident models;
        // queue_cleanup deduplicates IDs already present in both collections.
        partial_ids.extend(self.loaded_models.iter().copied());

        self.requests.clear();
        self.buffered_bytes = self.buffered_bytes.saturating_sub(waiting_bytes);
        self.loaded_models.clear();

        // The native model lifecycle retirement callback owns all manifest
        // models. Keep any unresolved partial cleanup records from earlier
        // parser failures, but do not queue the same model twice here.
        for model_id in partial_ids {
            self.queue_cleanup(model_id, false);
        }
    }

}

struct PendingDffAsset {
    checksum: u32,
    expected_size: u32,
    connection_generation: u32,
    bytes: Arc<Vec<u8>>,
    model_ids: Vec<i32>,
    attached_model_ids: Vec<i32>,
}

#[derive(Default)]
struct DffLoadQueueState {
    assets: VecDeque<PendingDffAsset>,
    buffered_bytes: usize,
    failed_model_ids: Vec<i32>,
}

impl DffLoadQueueState {
    #[cfg(test)]
    fn contains_asset_for_model(
        &self,
        model: &CustomVehicleModelRequestV1,
        connection_generation: u32,
    ) -> bool {
        self.assets.iter().any(|asset| {
            asset.connection_generation == connection_generation
                && asset.checksum == model.dff_checksum
                && asset.expected_size == model.dff_size
                && asset.model_ids.contains(&model.new_id)
        })
    }

    fn failed_for_model(&self, model_id: i32) -> bool {
        self.failed_model_ids.contains(&model_id)
    }

    fn bytes_for_model(
        &self,
        model: &CustomVehicleModelRequestV1,
        connection_generation: u32,
    ) -> Option<Arc<Vec<u8>>> {
        self.assets
            .iter()
            .find(|asset| {
                asset.connection_generation == connection_generation
                    && asset.checksum == model.dff_checksum
                    && asset.expected_size == model.dff_size
                    && asset.model_ids.contains(&model.new_id)
                    && !asset.attached_model_ids.contains(&model.new_id)
            })
            .map(|asset| Arc::clone(&asset.bytes))
    }

    fn enqueue(&mut self, request: PendingDffAsset) {
        if let Some(existing) = self.assets.iter_mut().find(|asset| {
            asset.checksum == request.checksum
                && asset.expected_size == request.expected_size
                && asset.connection_generation == request.connection_generation
        }) {
            for model_id in request.model_ids {
                if !existing.model_ids.contains(&model_id) {
                    existing.model_ids.push(model_id);
                }
                self.failed_model_ids.retain(|failed_id| *failed_id != model_id);
            }
            return;
        }

        for model_id in request.model_ids.iter().copied() {
            self.failed_model_ids.retain(|failed_id| *failed_id != model_id);
        }
        self.buffered_bytes = self.buffered_bytes.saturating_add(request.bytes.len());
        self.assets.push_back(request);
    }

    fn remove_asset(&mut self, checksum: u32, generation: u32) {
        if let Some(index) = self.assets.iter().position(|asset| {
            asset.checksum == checksum && asset.connection_generation == generation
        }) {
            let removed = self.assets.remove(index).expect("matched DFF asset exists");
            self.buffered_bytes = self.buffered_bytes.saturating_sub(removed.bytes.len());
        }
    }

    fn has_capacity_for(&self, byte_count: usize) -> bool {
        self.assets.len() < MAX_PENDING_TXD_LOADS
            && self
                .buffered_bytes
                .checked_add(byte_count)
                .is_some_and(|total| total <= MAX_PENDING_TXD_LOAD_BYTES)
    }

    fn mark_attached(&mut self, checksum: u32, generation: u32, model_id: i32) {
        if let Some(index) = self.assets.iter().position(|asset| {
            asset.checksum == checksum && asset.connection_generation == generation
        }) {
            let asset = &mut self.assets[index];
            if !asset.attached_model_ids.contains(&model_id) {
                asset.attached_model_ids.push(model_id);
            }
            if asset
                .model_ids
                .iter()
                .all(|candidate| asset.attached_model_ids.contains(candidate))
            {
                let removed = self.assets.remove(index).expect("matched DFF asset exists");
                self.buffered_bytes = self.buffered_bytes.saturating_sub(removed.bytes.len());
            }
        }

        self.failed_model_ids.retain(|failed_id| *failed_id != model_id);
    }

    fn mark_failed(&mut self, model_id: i32) {
        if !self.failed_model_ids.contains(&model_id) {
            self.failed_model_ids.push(model_id);
        }

        for index in (0..self.assets.len()).rev() {
            if self.assets[index].model_ids.contains(&model_id) {
                self.assets[index].model_ids.retain(|candidate| *candidate != model_id);
                let all_remaining_attached = self.assets[index]
                    .model_ids
                    .iter()
                    .all(|candidate| self.assets[index].attached_model_ids.contains(candidate));
                if self.assets[index].model_ids.is_empty() || all_remaining_attached {
                    let removed = self.assets.remove(index).expect("DFF asset index exists");
                    self.buffered_bytes = self.buffered_bytes.saturating_sub(removed.bytes.len());
                }
            }
        }
    }

    fn clear_waiting(&mut self) {
        self.assets.clear();
        self.buffered_bytes = 0;
        self.failed_model_ids.clear();
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
struct VehicleManifestFingerprint {
    model_type: u8,
    virtual_world: i32,
    base_id: i32,
    dff_checksum: u32,
    txd_checksum: u32,
    dff_size: u32,
    txd_size: u32,
    time_on: u8,
    time_off: u8,
}

impl VehicleManifestFingerprint {
    fn from_request(model: &CustomVehicleModelRequestV1) -> Self {
        Self {
            model_type: model.model_type,
            virtual_world: model.virtual_world,
            base_id: model.base_id,
            dff_checksum: model.dff_checksum,
            txd_checksum: model.txd_checksum,
            dff_size: model.dff_size,
            txd_size: model.txd_size,
            time_on: model.time_on,
            time_off: model.time_off,
        }
    }
}

#[derive(Default)]
struct VehicleLifecycleState {
    known_model_generations: Vec<(i32, VehicleManifestFingerprint)>,
    retiring_model_ids: VecDeque<i32>,
    failed_model_ids: Vec<i32>,
}

impl VehicleLifecycleState {
    // Returns true only when this exact manifest generation may be activated.
    // A changed manifest with the same custom ID must first retire the previous
    // generation, even when the C++ controller has not allocated a model-info
    // entry yet (and therefore cannot detect ModelReplacementRequired itself).
    fn register_model(&mut self, model: &CustomVehicleModelRequestV1) -> bool {
        let model_id = model.new_id;
        if self.retiring_model_ids.contains(&model_id) {
            return false;
        }

        let fingerprint = VehicleManifestFingerprint::from_request(model);
        if let Some((_, current)) = self
            .known_model_generations
            .iter()
            .find(|(known_id, _)| *known_id == model_id)
        {
            if *current == fingerprint {
                return true;
            }

            self.requeue_retiring(model_id);
            return false;
        }

        self.known_model_generations.push((model_id, fingerprint));
        self.failed_model_ids.retain(|failed_id| *failed_id != model_id);
        true
    }

    fn is_failed(&self, model_id: i32) -> bool {
        self.failed_model_ids.contains(&model_id)
    }

    fn mark_failed(&mut self, model_id: i32) {
        if !self.failed_model_ids.contains(&model_id) {
            self.failed_model_ids.push(model_id);
        }
    }

    fn begin_retirement(&mut self) {
        self.failed_model_ids.clear();
        for (model_id, _) in std::mem::take(&mut self.known_model_generations) {
            if !self.retiring_model_ids.contains(&model_id) {
                self.retiring_model_ids.push_back(model_id);
            }
        }
    }

    fn take_retiring(&mut self) -> Option<i32> {
        self.retiring_model_ids.pop_front()
    }

    fn requeue_retiring(&mut self, model_id: i32) {
        if !self.retiring_model_ids.contains(&model_id) {
            self.retiring_model_ids.push_back(model_id);
        }
    }

    fn finish_retiring(&mut self, model_id: i32) {
        self.retiring_model_ids.retain(|candidate| *candidate != model_id);
        self.known_model_generations
            .retain(|(candidate, _)| *candidate != model_id);
        self.failed_model_ids.retain(|candidate| *candidate != model_id);
    }

    fn has_pending_retirement(&self) -> bool {
        !self.retiring_model_ids.is_empty()
    }
}

#[derive(Clone, Copy)]
struct BoundVehicleRecord {
    vehicle_id: u16,
    gta_vehicle_handle: i32,
}

struct BridgeContext {
    adapter: AtomicPtr<CustomVehicleAdapter>,
    vehicle_model_backend: AtomicPtr<CustomVehicleNativeVehicleModelBackend>,
    dff_load_queue: Mutex<DffLoadQueueState>,
    dff_load_queue_changed: Condvar,
    vehicle_lifecycle: Mutex<VehicleLifecycleState>,
    session_completion: Mutex<()>,
    pending_vehicles: AtomicPtr<CustomVehiclePendingVehicleQueue>,
    pending_vehicle_removals: Mutex<VecDeque<u16>>,
    bound_vehicles: Mutex<Vec<BoundVehicleRecord>>,
    txd_slot_registry: AtomicPtr<CustomVehicleNativeTxdSlotRegistry>,
    txd_slot_operations: Mutex<TxdSlotOperationState>,
    txd_load_queue: Mutex<TxdLoadQueueState>,
    txd_load_queue_changed: Condvar,
    connection_generation: AtomicU32,
    hooks_ready: AtomicBool,
    outgoing: Sender<WorkerMessage<OutgoingRpc>>,
    downloads: Sender<WorkerMessage<DownloadJob>>,
    connection_events: Sender<ConnectionEvent>,
    cache_root: PathBuf,
    native_tick_registered: AtomicBool,
    game_thread_tick_count: AtomicU32,
    pending_vehicle_count_on_game_thread: AtomicUsize,
    pending_vehicle_base_exists_on_game_thread: AtomicBool,
    pending_vehicle_id_on_game_thread: AtomicU32,
    pending_vehicle_gta_handle_on_game_thread: AtomicI32,
    pending_vehicle_native_model_id_on_game_thread: AtomicI32,
    pending_vehicle_swap_preflight_status_on_game_thread: AtomicI32,
    pending_vehicle_entity_vtable_on_game_thread: AtomicU32,
    pending_vehicle_set_model_index_address_on_game_thread: AtomicU32,
    pending_vehicle_delete_rw_object_address_on_game_thread: AtomicU32,
    pending_vehicle_vehicle_type_on_game_thread: AtomicI32,
    pending_vehicle_dispatch_family_on_game_thread: AtomicU32,
    txd_pool_slot_probe_request: AtomicI32,
    txd_pool_slot_probe_result: AtomicI32,
    stopping: AtomicBool,
}

unsafe extern "C" fn native_txd_slot_allocate_callback(
    user_data: *mut c_void,
    txd_pool_slot: *mut i32,
) -> i32 {
    if user_data.is_null() || txd_pool_slot.is_null() {
        return 0;
    }

    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
        let callback_context =
            &*user_data.cast::<NativeTxdSlotCallbackContext>();
        if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
            .contains(&callback_context.custom_model_id)
        {
            return 0;
        }

        // The native allocator is called only from the verified game-thread tick.
        if custom_vehicle_windows_native_allocate_txd_slot(
            callback_context.custom_model_id,
            txd_pool_slot,
        ) == 1
        {
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn native_txd_slot_rollback_callback(
    _user_data: *mut c_void,
    txd_pool_slot: i32,
) {
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
        let _ = custom_vehicle_windows_native_rollback_empty_txd_slot(txd_pool_slot);
    }));
}

unsafe extern "C" fn native_txd_slot_vacancy_callback(
    _user_data: *mut c_void,
    txd_pool_slot: i32,
) -> i32 {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
        // The portable C++ registry treats any nonzero callback value as vacant.
        // Normalize native status codes so only an exact success can release a slot.
        normalize_native_txd_slot_vacancy(
            custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot),
        )
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn native_model_slot_vacancy_callback(
    user_data: *mut c_void,
    native_model_slot: i32,
) -> i32 {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        if user_data.is_null() {
            return 0;
        }
        unsafe { custom_vehicle_windows_native_is_model_info_slot_vacant(native_model_slot) }
            .eq(&1) as i32
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn native_model_create_callback(
    user_data: *mut c_void,
    native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
) -> i32 {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
        if user_data.is_null() || model.is_null() {
            return 0;
        }
        let request = &*model;
        if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
            .contains(&request.new_id)
        {
            return 0;
        }

        let status = custom_vehicle_windows_native_create_vehicle_model_info(
            request.new_id,
            native_model_slot,
            request.base_id,
        );
        if status == 1 || status == 2 { 1 } else { 0 }
    }))
    .unwrap_or(0)
}

unsafe extern "C" fn native_model_assets_callback(
    user_data: *mut c_void,
    _native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
) -> i32 {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
        if user_data.is_null() || model.is_null() {
            return NATIVE_ASSET_LOAD_FAILED;
        }
        let context = &*user_data.cast::<BridgeContext>();
        let request = &*model;
        if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
            .contains(&request.new_id)
        {
            return NATIVE_ASSET_LOAD_FAILED;
        }

        let adapter = context.adapter();
        if adapter.is_null()
            || custom_vehicle_adapter_is_model_ready(adapter, request.new_id) != 1
        {
            return NATIVE_ASSET_LOAD_PENDING;
        }

        let txd_loaded = context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .loaded_models
            .contains(&request.new_id);
        if !txd_loaded {
            return NATIVE_ASSET_LOAD_PENDING;
        }

        let generation = context.connection_generation.load(Ordering::Acquire);
        let dff_queue = context
            .dff_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        if dff_queue.failed_for_model(request.new_id) {
            return NATIVE_ASSET_LOAD_FAILED;
        }
        if dff_queue.bytes_for_model(request, generation).is_none() {
            return NATIVE_ASSET_LOAD_PENDING;
        }
        NATIVE_ASSET_LOAD_READY
    }))
    .unwrap_or(NATIVE_ASSET_LOAD_FAILED)
}

unsafe extern "C" fn native_model_attach_callback(
    user_data: *mut c_void,
    native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
) -> i32 {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
        if user_data.is_null() || model.is_null() {
            return NATIVE_ATTACH_FAILED;
        }
        let context = &*user_data.cast::<BridgeContext>();
        let request = &*model;
        let generation = context.connection_generation.load(Ordering::Acquire);
        if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
            .contains(&request.new_id)
        {
            return NATIVE_ATTACH_FAILED;
        }

        let adapter = context.adapter();
        if adapter.is_null()
            || custom_vehicle_adapter_is_model_ready(adapter, request.new_id) != 1
        {
            return NATIVE_ATTACH_PENDING;
        }

        let txd_loaded = context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .loaded_models
            .contains(&request.new_id);
        if !txd_loaded {
            return NATIVE_ATTACH_PENDING;
        }

        let bytes = {
            let dff_queue = context
                .dff_load_queue
                .lock()
                .unwrap_or_else(|error| error.into_inner());
            if dff_queue.failed_for_model(request.new_id) {
                return NATIVE_ATTACH_FAILED;
            }
            dff_queue.bytes_for_model(request, generation)
        };
        let Some(bytes) = bytes else {
            return NATIVE_ATTACH_PENDING;
        };

        // A prior attach attempt may have left a cleanup-pending clump/collision.
        // Retry its native teardown before parsing a second DFF into the same clone.
        if custom_vehicle_windows_native_unload_vehicle_dff(
            request.new_id,
            native_model_slot,
        ) != 1
        {
            return NATIVE_ATTACH_PENDING;
        }

        // This callback is invoked only by VehicleModelLifecycleController from
        // the verified game-thread tick. The Arc keeps the DFF buffer alive until
        // RpClumpStreamRead and stream close have returned.
        let status = custom_vehicle_windows_native_load_vehicle_dff_from_memory(
            request.new_id,
            native_model_slot,
            bytes.as_ptr(),
            bytes.len(),
        );

        if status == 1 {
            if context.connection_generation.load(Ordering::Acquire) != generation {
                let _ = custom_vehicle_windows_native_unload_vehicle_dff(
                    request.new_id,
                    native_model_slot,
                );
                return NATIVE_ATTACH_FAILED;
            }

            let mut queue = context
                .dff_load_queue
                .lock()
                .unwrap_or_else(|error| error.into_inner());
            queue.mark_attached(request.dff_checksum, generation, request.new_id);
            drop(queue);
            context.dff_load_queue_changed.notify_all();
            return NATIVE_ATTACH_READY;
        }

        if status == -5 || status == -8 {
            // Collision/clump rollback is uncertain. Ask the native unload path
            // to retry; keep the lifecycle stage pending and retain the buffer.
            let _ = custom_vehicle_windows_native_unload_vehicle_dff(
                request.new_id,
                native_model_slot,
            );
            return NATIVE_ATTACH_PENDING;
        }

        if status == 0 {
            let mut capacity = 0;
            let mut free_slots = 0;
            if custom_vehicle_windows_native_get_vehicle_structure_pool_status(
                &mut capacity,
                &mut free_slots,
            ) == 1
                && free_slots == 0
            {
                return NATIVE_ATTACH_PENDING;
            }
        }

        context
            .dff_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .mark_failed(request.new_id);
        context.dff_load_queue_changed.notify_all();
        NATIVE_ATTACH_FAILED
    }))
    .unwrap_or(NATIVE_ATTACH_FAILED)
}

fn release_model_txd_resources(
    context: &BridgeContext,
    custom_model_id: i32,
) -> bool {
    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    if registry.is_null() {
        return true;
    }

    let mut txd_pool_slot = -1;
    let mut txd_resource_id = -1;
    let found = unsafe {
        custom_vehicle_native_txd_slot_registry_find(
            registry,
            custom_model_id,
            &mut txd_pool_slot,
            &mut txd_resource_id,
        )
    } == 1;
    if !found {
        return true;
    }

    if unsafe { custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot) } != 1 {
        // Before DFF attachment, the backend still owns the temporary loader
        // reference and can abort it directly.
        let abort_status = unsafe {
            custom_vehicle_windows_native_abort_txd_memory_load(custom_model_id)
        };

        if abort_status != 1 {
            // After DeleteRwObject, the clump's final CTxdStore::RemoveRef has
            // already triggered CStreaming::RemoveModel and removed the
            // dictionary. The backend must now remove the empty TxdDef pool
            // slot through its separate finalizer.
            let _ = unsafe {
                custom_vehicle_windows_native_finalize_released_txd_slot(custom_model_id)
            };
        }
    }

    if unsafe { custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot) } != 1 {
        return false;
    }

    release_native_txd_slot_mapping(context, custom_model_id)
}

unsafe extern "C" fn native_model_destroy_callback(
    user_data: *mut c_void,
    native_model_slot: i32,
    model: *const CustomVehicleModelRequestV1,
    completed_stage: u8,
) -> i32 {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| unsafe {
        if user_data.is_null() || model.is_null() {
            return 0;
        }
        let context = &*user_data.cast::<BridgeContext>();
        let request = &*model;

        // Unload is idempotent for a clone with no clump and retries any
        // cleanup-pending native DFF/clump state left by an earlier callback.
        let model_info_vacant =
            custom_vehicle_windows_native_is_model_info_slot_vacant(native_model_slot) == 1;
        if !model_info_vacant
            && completed_stage >= NATIVE_MODEL_STAGE_MODEL_INFO_CREATED
            && custom_vehicle_windows_native_unload_vehicle_dff(
                request.new_id,
                native_model_slot,
            ) != 1
        {
            return 0;
        }

        if custom_vehicle_windows_native_destroy_vehicle_model_info(
            request.new_id,
            native_model_slot,
        ) != 1
        {
            return 0;
        }

        if !release_model_txd_resources(context, request.new_id) {
            return 0;
        }

        context
            .dff_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .mark_failed(request.new_id);
        context.dff_load_queue_changed.notify_all();

        context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .loaded_models
            .retain(|model_id| *model_id != request.new_id);

        1
    }))
    .unwrap_or(0)
}

fn native_vehicle_model_callbacks(
    context: &BridgeContext,
) -> CustomVehicleNativeVehicleModelCallbacksV1 {
    CustomVehicleNativeVehicleModelCallbacksV1 {
        struct_size: std::mem::size_of::<CustomVehicleNativeVehicleModelCallbacksV1>() as u32,
        abi_version: 1,
        user_data: (context as *const BridgeContext).cast_mut().cast(),
        is_slot_vacant: Some(native_model_slot_vacancy_callback),
        create_model_info: Some(native_model_create_callback),
        request_or_poll_vehicle_assets: Some(native_model_assets_callback),
        attach_vehicle_clump: Some(native_model_attach_callback),
        destroy_model: Some(native_model_destroy_callback),
    }
}

fn prepare_vehicle_manifest_generations(context: &BridgeContext) -> bool {
    // Retirement is deliberately discovered before the TXD download queue is
    // consumed. Otherwise a new TXD request using the same custom ID could see
    // the previous generation's loaded_models marker/native mapping and ACK
    // without loading the replacement dictionary.
    if context
        .vehicle_lifecycle
        .lock()
        .unwrap_or_else(|error| error.into_inner())
        .has_pending_retirement()
    {
        return true;
    }

    let adapter = context.adapter();
    if adapter.is_null() {
        return false;
    }

    let model_count = unsafe { custom_vehicle_adapter_model_count(adapter) };
    for index in 0..model_count {
        let mut model = CustomVehicleModelRequestV1::default();
        if unsafe { custom_vehicle_adapter_copy_model(adapter, index, &mut model) } == 1 {
            context
                .vehicle_lifecycle
                .lock()
                .unwrap_or_else(|error| error.into_inner())
                .register_model(&model);
        }
    }

    context
        .vehicle_lifecycle
        .lock()
        .unwrap_or_else(|error| error.into_inner())
        .has_pending_retirement()
}

fn process_pending_vehicle_model_lifecycle(context: &BridgeContext) -> bool {
    let backend = context.vehicle_model_backend.load(Ordering::Acquire);
    if backend.is_null() {
        return false;
    }

    let callbacks = native_vehicle_model_callbacks(context);
    let retiring = context
        .vehicle_lifecycle
        .lock()
        .unwrap_or_else(|error| error.into_inner())
        .take_retiring();

    if let Some(custom_model_id) = retiring {
        let mut native_model_slot = -1;
        let found = unsafe {
            custom_vehicle_native_vehicle_model_backend_find(
                backend,
                custom_model_id,
                &mut native_model_slot,
            )
        } == 1;

        let status = if found {
            unsafe {
                custom_vehicle_native_vehicle_model_backend_retire(
                    backend,
                    custom_model_id,
                    &callbacks,
                )
            }
        } else {
            NATIVE_MODEL_BACKEND_NOT_FOUND
        };

        match status {
            NATIVE_MODEL_BACKEND_RELEASED | NATIVE_MODEL_BACKEND_NOT_FOUND => {
                // Models that never entered the native model lifecycle can
                // still own a downloaded TXD slot. Clean that standalone asset.
                if !found && !release_model_txd_resources(context, custom_model_id) {
                    context
                        .vehicle_lifecycle
                        .lock()
                        .unwrap_or_else(|error| error.into_inner())
                        .requeue_retiring(custom_model_id);
                    return true;
                }
                context
                    .txd_load_queue
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .loaded_models
                    .retain(|model_id| *model_id != custom_model_id);
                context
                    .vehicle_lifecycle
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .finish_retiring(custom_model_id);
            }
            NATIVE_MODEL_BACKEND_IN_USE
            | NATIVE_MODEL_BACKEND_CLEANUP_PENDING
            | NATIVE_MODEL_BACKEND_INVALID_REQUEST
            | NATIVE_MODEL_BACKEND_RETIRING => {
                context
                    .vehicle_lifecycle
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .requeue_retiring(custom_model_id);
            }
            _ => {
                // Unknown failures remain retired. Do not discard the ID or make
                // any model-info/TXD slot reusable without a successful cleanup.
                context
                    .vehicle_lifecycle
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .requeue_retiring(custom_model_id);
            }
        }
        return true;
    }

    let adapter = context.adapter();
    if adapter.is_null() {
        return false;
    }

    let model_count = unsafe { custom_vehicle_adapter_model_count(adapter) };
    let mut model_requests = Vec::new();
    for index in 0..model_count {
        let mut model = CustomVehicleModelRequestV1::default();
        if unsafe { custom_vehicle_adapter_copy_model(adapter, index, &mut model) } == 1 {
            model_requests.push(model);
        }
    }

    for model in model_requests {
        let failed = context
            .vehicle_lifecycle
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .is_failed(model.new_id);
        if failed
            || unsafe { custom_vehicle_adapter_is_model_ready(adapter, model.new_id) } != 1
        {
            continue;
        }
        if unsafe { custom_vehicle_native_vehicle_model_backend_is_active(backend, model.new_id) } == 1 {
            continue;
        }

        let mut native_model_slot = -1;
        let status = unsafe {
            custom_vehicle_native_vehicle_model_backend_activate(
                backend,
                &model,
                1,
                &callbacks,
                &mut native_model_slot,
            )
        };

        // Temporary conditions remain retryable. Permanent create/load/attach
        // errors are quarantined for this session to avoid an infinite rebuild
        // loop on every game tick.
        if matches!(status, -6 | -7 | -8) {
            context
                .vehicle_lifecycle
                .lock()
                .unwrap_or_else(|error| error.into_inner())
                .mark_failed(model.new_id);
        } else if status == NATIVE_MODEL_BACKEND_REPLACEMENT_REQUIRED {
            // The manifest changed while an older generation still owns the
            // same custom ID. Retire the old native clone first; after cleanup,
            // the current manifest entry is re-registered and activated.
            context
                .vehicle_lifecycle
                .lock()
                .unwrap_or_else(|error| error.into_inner())
                .requeue_retiring(model.new_id);
        } else if status == NATIVE_MODEL_BACKEND_CLEANUP_PENDING
            || status == NATIVE_MODEL_BACKEND_RETIRING
        {
            context
                .vehicle_lifecycle
                .lock()
                .unwrap_or_else(|error| error.into_inner())
                .requeue_retiring(model.new_id);
        }

        // The controller records Reserved/ModelInfoCreated/AssetsLoaded stages.
        // One activation attempt per game tick is enough to preserve pool capacity.
        return true;
    }

    false
}

fn execute_txd_slot_operation(
    context: &BridgeContext,
    request: TxdSlotOperationRequest,
) -> TxdSlotOperationResult {
    let mut result = TxdSlotOperationResult {
        kind: request.kind,
        custom_model_id: request.custom_model_id,
        status: -100,
        txd_pool_slot: -1,
        txd_resource_id: -1,
    };

    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    if registry.is_null() {
        return result;
    }

    match request.kind {
        TxdSlotOperationKind::Allocate => {
            let mut callback_context = NativeTxdSlotCallbackContext {
                custom_model_id: request.custom_model_id,
            };
            let mut txd_pool_slot = -1;
            let mut txd_resource_id = -1;
            result.status = unsafe {
                custom_vehicle_native_txd_slot_registry_reserve(
                    registry,
                    request.custom_model_id,
                    Some(native_txd_slot_allocate_callback),
                    Some(native_txd_slot_rollback_callback),
                    (&mut callback_context as *mut NativeTxdSlotCallbackContext).cast(),
                    &mut txd_pool_slot,
                    &mut txd_resource_id,
                )
            };

            if result.status == 1 || result.status == 2 {
                result.txd_pool_slot = txd_pool_slot;
                result.txd_resource_id = txd_resource_id;
            }
        }
        TxdSlotOperationKind::Release => {
            let mut txd_pool_slot = -1;
            let mut txd_resource_id = -1;
            if unsafe {
                custom_vehicle_native_txd_slot_registry_find(
                    registry,
                    request.custom_model_id,
                    &mut txd_pool_slot,
                    &mut txd_resource_id,
                )
            } != 1
            {
                result.status = 0;
                return result;
            }

            if unsafe {
                custom_vehicle_native_txd_slot_registry_retire(
                    registry,
                    request.custom_model_id,
                )
            } != 1
            {
                result.status = 0;
                return result;
            }

            // Try the native loaded-TXD abort first. It succeeds only while
            // this backend still owns the sole loader reference; otherwise the
            // empty-slot rollback below remains a no-op and vacancy stays false.
            let _abort_result = unsafe {
                custom_vehicle_windows_native_abort_txd_memory_load(request.custom_model_id)
            };

            // This helper either rolls back an empty entry or confirms that a
            // completed native teardown already removed it and clears our ledger.
            let rollback_or_confirm = unsafe {
                custom_vehicle_windows_native_rollback_empty_txd_slot(txd_pool_slot)
            };
            let native_vacant = unsafe {
                custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot)
            };

            if rollback_or_confirm < 0 || native_vacant != 1 {
                // A negative native result indicates an unsafe profile/layout.
                // Keep the retired mapping so no caller can reuse it after a failed check.
                result.status = if rollback_or_confirm < 0 || native_vacant == -2 {
                    -100
                } else {
                    -3
                };
                result.txd_pool_slot = txd_pool_slot;
                result.txd_resource_id = txd_resource_id;
                return result;
            }

            result.status = unsafe {
                custom_vehicle_native_txd_slot_registry_release(
                    registry,
                    request.custom_model_id,
                    txd_pool_slot,
                    Some(native_txd_slot_vacancy_callback),
                    ptr::null_mut(),
                )
            };
            result.txd_pool_slot = txd_pool_slot;
            result.txd_resource_id = txd_resource_id;
        }
    }

    result
}

fn release_native_txd_slot_mapping(
    context: &BridgeContext,
    custom_model_id: i32,
) -> bool {
    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    if registry.is_null() {
        return false;
    }

    let mut txd_pool_slot = -1;
    let mut txd_resource_id = -1;
    if unsafe {
        custom_vehicle_native_txd_slot_registry_find(
            registry,
            custom_model_id,
            &mut txd_pool_slot,
            &mut txd_resource_id,
        )
    } != 1
    {
        // Idempotent teardown: once the portable registry no longer owns this
        // model, there is no TXD slot this helper is allowed to release.
        return true;
    }

    // Retire before native teardown so the mapping cannot be reused mid-cleanup.
    if unsafe {
        custom_vehicle_native_txd_slot_registry_retire(registry, custom_model_id)
    } != 1
    {
        return false;
    }

    let rollback = unsafe {
        custom_vehicle_windows_native_rollback_empty_txd_slot(txd_pool_slot)
    };
    let vacant = unsafe { custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot) };
    // A completed native abort clears its ownership ledger itself; in that
    // case rollback returns 0 while the independent pool/streaming vacancy
    // probe still returns 1. Accept only non-negative rollback plus vacancy.
    if rollback < 0 || vacant != 1 {
        return false;
    }

    unsafe {
        custom_vehicle_native_txd_slot_registry_release(
            registry,
            custom_model_id,
            txd_pool_slot,
            Some(native_txd_slot_vacancy_callback),
            ptr::null_mut(),
        ) == 1
    }
}

fn retire_txd_mapping_after_cleanup_failure(context: &BridgeContext, custom_model_id: i32) {
    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    if !registry.is_null() {
        unsafe {
            let _ = custom_vehicle_native_txd_slot_registry_retire(registry, custom_model_id);
        }
    }
}

fn reserve_or_find_txd_slot(
    context: &BridgeContext,
    custom_model_id: i32,
) -> Result<(i32, i32), i32> {
    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    if registry.is_null() {
        return Err(-100);
    }

    let mut txd_pool_slot = -1;
    let mut txd_resource_id = -1;
    let mut callback_context = NativeTxdSlotCallbackContext { custom_model_id };

    // Reserve is idempotent for an active mapping and rejects a retired mapping.
    // A plain find() would still return a retired mapping and could accidentally
    // let a new asset load reuse a slot whose native teardown is incomplete.
    let status = unsafe {
        custom_vehicle_native_txd_slot_registry_reserve(
            registry,
            custom_model_id,
            Some(native_txd_slot_allocate_callback),
            Some(native_txd_slot_rollback_callback),
            (&mut callback_context as *mut NativeTxdSlotCallbackContext).cast(),
            &mut txd_pool_slot,
            &mut txd_resource_id,
        )
    };
    if status == 1 || status == 2 {
        Ok((txd_pool_slot, txd_resource_id))
    } else {
        Err(status)
    }
}

fn queue_txd_cleanup(
    context: &BridgeContext,
    custom_model_id: i32,
    native_teardown_complete: bool,
) {
    context
        .txd_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner())
        .queue_cleanup(custom_model_id, native_teardown_complete);
    context.txd_load_queue_changed.notify_all();
}

fn abort_loaded_txd_models(context: &BridgeContext, model_ids: &[i32]) -> bool {
    let mut cleanup_succeeded = true;
    for custom_model_id in model_ids.iter().rev().copied() {
        let aborted = unsafe {
            custom_vehicle_windows_native_abort_txd_memory_load(custom_model_id)
        } == 1;
        let finalized = !aborted
            && unsafe {
                custom_vehicle_windows_native_finalize_released_txd_slot(custom_model_id)
            } == 1;
        if !aborted && !finalized {
            retire_txd_mapping_after_cleanup_failure(context, custom_model_id);
            queue_txd_cleanup(context, custom_model_id, false);
            cleanup_succeeded = false;
            continue;
        }

        if !release_native_txd_slot_mapping(context, custom_model_id) {
            retire_txd_mapping_after_cleanup_failure(context, custom_model_id);
            queue_txd_cleanup(context, custom_model_id, true);
            cleanup_succeeded = false;
        }
    }
    cleanup_succeeded
}

fn load_txd_for_model(
    context: &BridgeContext,
    custom_model_id: i32,
    bytes: &[u8],
) -> TxdLoadOperationResult {
    let (txd_pool_slot, txd_resource_id) =
        match reserve_or_find_txd_slot(context, custom_model_id) {
            Ok(mapping) => mapping,
            Err(status) => {
                return TxdLoadOperationResult {
                    checksum: 0,
                    custom_model_id,
                    status,
                    txd_pool_slot: -1,
                    txd_resource_id: -1,
                };
            }
        };

    // The request retains its Arc<Vec<u8>> until this synchronous native call
    // and RenderWare stream close have returned on the verified game thread.
    let native_status = unsafe {
        custom_vehicle_windows_native_load_txd_from_memory(
            custom_model_id,
            bytes.as_ptr(),
            bytes.len(),
        )
    };

    let mut status = native_status;
    if native_status == 0 {
        if !release_native_txd_slot_mapping(context, custom_model_id) {
            status = -11; // Empty slot rollback could not be confirmed.
        }
    } else if native_status == 3 {
        if !abort_loaded_txd_models(context, &[custom_model_id]) {
            status = -10; // Keep partial native state reserved for safe cleanup.
        }
    } else if native_status == -1 || native_status == -2 {
        // These codes are returned before RenderWare parsing mutates the slot.
        // Attempt empty-slot rollback; profile failure leaves the mapping retired.
        if !release_native_txd_slot_mapping(context, custom_model_id) {
            status = -11;
        }
    } else if native_status < 0 {
        // Ownership/reference mismatches are ambiguous: do not guess that the
        // native slot is empty, and never expose it for another allocation.
        retire_txd_mapping_after_cleanup_failure(context, custom_model_id);
    }

    TxdLoadOperationResult {
        checksum: 0,
        custom_model_id,
        status,
        txd_pool_slot,
        txd_resource_id,
    }
}

fn process_pending_txd_cleanup(context: &BridgeContext) -> bool {
    let cleanup = context
        .txd_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner())
        .take_cleanup();
    let Some(mut cleanup) = cleanup else {
        return false;
    };

    if !cleanup.native_teardown_complete {
        let registry = context.txd_slot_registry.load(Ordering::Acquire);
        let mut slot = -1;
        let mut resource_id = -1;
        let has_mapping = !registry.is_null()
            && unsafe {
                custom_vehicle_native_txd_slot_registry_find(
                    registry,
                    cleanup.custom_model_id,
                    &mut slot,
                    &mut resource_id,
                )
            } == 1;

        if !has_mapping {
            // Lifecycle retirement or an earlier cleanup may already have
            // released this model's TXD mapping.
            context.txd_load_queue_changed.notify_all();
            return true;
        }

        let aborted = unsafe {
            custom_vehicle_windows_native_abort_txd_memory_load(cleanup.custom_model_id)
        } == 1;
        let finalized = !aborted
            && unsafe {
                custom_vehicle_windows_native_finalize_released_txd_slot(cleanup.custom_model_id)
            } == 1;
        if aborted || finalized {
            cleanup.native_teardown_complete = true;
        } else {
            // If abort/finalization did not complete, accept only an exact native
            // vacancy proof. Otherwise retain the retired mapping for another tick.
            let registry = context.txd_slot_registry.load(Ordering::Acquire);
            let mut slot = -1;
            let mut resource_id = -1;
            let has_mapping = !registry.is_null()
                && unsafe {
                    custom_vehicle_native_txd_slot_registry_find(
                        registry,
                        cleanup.custom_model_id,
                        &mut slot,
                        &mut resource_id,
                    )
                } == 1;
            if !has_mapping
                || unsafe { custom_vehicle_windows_native_is_txd_slot_vacant(slot) } != 1
            {
                retire_txd_mapping_after_cleanup_failure(context, cleanup.custom_model_id);
                context
                    .txd_load_queue
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .requeue_cleanup(cleanup);
                context.txd_load_queue_changed.notify_all();
                return true;
            }
            cleanup.native_teardown_complete = true;
        }
    }

    if !release_native_txd_slot_mapping(context, cleanup.custom_model_id) {
        retire_txd_mapping_after_cleanup_failure(context, cleanup.custom_model_id);
        context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .requeue_cleanup(cleanup);
    }
    context.txd_load_queue_changed.notify_all();
    true
}

fn process_pending_txd_load(context: &BridgeContext) {
    let request = {
        let mut queue = context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        queue.take()
    };
    let Some(mut request) = request else {
        return;
    };

    if request.connection_generation != context.connection_generation.load(Ordering::Acquire) {
        let cleanup_succeeded = abort_loaded_txd_models(context, &request.loaded_model_ids);
        let result = TxdLoadOperationResult {
            checksum: request.checksum,
            custom_model_id: -1,
            status: if cleanup_succeeded { -15 } else { -10 },
            txd_pool_slot: -1,
            txd_resource_id: -1,
        };
        context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .finish(request, false, result);
        context.txd_load_queue_changed.notify_all();
        return;
    }

    if request.expected_size as usize != request.bytes.len() {
        let cleanup_succeeded = abort_loaded_txd_models(context, &request.loaded_model_ids);
        let result = TxdLoadOperationResult {
            checksum: request.checksum,
            custom_model_id: -1,
            status: if cleanup_succeeded { -14 } else { -10 },
            txd_pool_slot: -1,
            txd_resource_id: -1,
        };
        context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .finish(request, false, result);
        context.txd_load_queue_changed.notify_all();
        return;
    }

    {
        let queue = context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        request
            .model_ids
            .retain(|model_id| !queue.loaded_models.contains(model_id));
    }

    let Some(custom_model_id) = request.model_ids.pop_front() else {
        // Every matching model was loaded by an earlier transfer in this
        // connection. Complete the server request without loading a model twice.
        {
            let mut queue = context
                .txd_load_queue
                .lock()
                .unwrap_or_else(|error| error.into_inner());
            if request.connection_generation
                != context.connection_generation.load(Ordering::Acquire)
            {
                drop(queue);
                let cleanup_succeeded =
                    abort_loaded_txd_models(context, &request.loaded_model_ids);
                let result = TxdLoadOperationResult {
                    checksum: request.checksum,
                    custom_model_id: -1,
                    status: if cleanup_succeeded { -15 } else { -10 },
                    txd_pool_slot: -1,
                    txd_resource_id: -1,
                };
                context
                    .txd_load_queue
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .finish(request, false, result);
                context.txd_load_queue_changed.notify_all();
                return;
            }

            // Keep the current buffer counted as active, but allow a later
            // transfer for this checksum to be queued before the ACK arrives.
            queue.allow_next_transfer();
        }

        let adapter = context.adapter();
        let completed = complete_asset_for_generation(
            context,
            request.connection_generation,
            adapter,
            ASSET_TYPE_TXD,
            request.checksum,
            request.bytes.as_slice(),
        );

        let mut queue = context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        let same_generation =
            request.connection_generation == context.connection_generation.load(Ordering::Acquire);

        if completed && same_generation {
            queue.record_loaded_models(&request.loaded_model_ids);
        }
        drop(queue);

        let cleanup_succeeded = if completed && same_generation {
            true
        } else {
            abort_loaded_txd_models(context, &request.loaded_model_ids)
        };

        let result = TxdLoadOperationResult {
            checksum: request.checksum,
            custom_model_id: -1,
            status: if completed && same_generation {
                2
            } else if !cleanup_succeeded {
                -10
            } else if same_generation {
                -13
            } else {
                -15
            },
            txd_pool_slot: -1,
            txd_resource_id: -1,
        };

        context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .finish(request, false, result);
        context.txd_load_queue_changed.notify_all();
        return;
    };

    let mut result = load_txd_for_model(context, custom_model_id, request.bytes.as_slice());
    result.checksum = request.checksum;

    if result.status == NATIVE_TXD_SLOT_RETIRING {
        // A prior session/explicit release still owns the retiring mapping.
        // Keep this verified buffer and retry only after the game-thread cleanup
        // queue has had a chance to confirm teardown and release the registry.
        request.model_ids.push_front(custom_model_id);
        context
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .finish(request, true, result);
        context.txd_load_queue_changed.notify_all();
        return;
    }

    if result.status == 1 || result.status == 2 {
        request.loaded_model_ids.push(custom_model_id);

        if !request.model_ids.is_empty() {
            // Requeue only while the same multiplayer session still owns this transfer.
            let mut queue = context
                .txd_load_queue
                .lock()
                .unwrap_or_else(|error| error.into_inner());
            if request.connection_generation == context.connection_generation.load(Ordering::Acquire) {
                queue.finish(request, true, result);
                drop(queue);
                context.txd_load_queue_changed.notify_all();
                return;
            }
            drop(queue);

            if !abort_loaded_txd_models(context, &request.loaded_model_ids) {
                result.status = -10;
            } else {
                result.status = -15;
            }
        } else {
            {
                let mut queue = context
                    .txd_load_queue
                    .lock()
                    .unwrap_or_else(|error| error.into_inner());
                if request.connection_generation
                    != context.connection_generation.load(Ordering::Acquire)
                {
                    drop(queue);
                    if !abort_loaded_txd_models(context, &request.loaded_model_ids) {
                        result.status = -10;
                    } else {
                        result.status = -15;
                    }
                    context
                        .txd_load_queue
                        .lock()
                        .unwrap_or_else(|error| error.into_inner())
                        .finish(request, false, result);
                    context.txd_load_queue_changed.notify_all();
                    return;
                }
                queue.allow_next_transfer();
            }

            let adapter = context.adapter();
            let completed = complete_asset_for_generation(
                context,
                request.connection_generation,
                adapter,
                ASSET_TYPE_TXD,
                request.checksum,
                request.bytes.as_slice(),
            );

            if completed {
                // Publish ownership while holding the queue lock. Session reset
                // takes the same lock before advancing its generation, so either
                // this model is recorded for disconnect cleanup or it is aborted.
                let mut queue = context
                    .txd_load_queue
                    .lock()
                    .unwrap_or_else(|error| error.into_inner());
                if request.connection_generation == context.connection_generation.load(Ordering::Acquire) {
                    queue.record_loaded_models(&request.loaded_model_ids);
                    queue.finish(request, false, result);
                    drop(queue);
                    context.txd_load_queue_changed.notify_all();
                    return;
                }
                drop(queue);

                if !abort_loaded_txd_models(context, &request.loaded_model_ids) {
                    result.status = -10;
                } else {
                    result.status = -15;
                }
            } else if !abort_loaded_txd_models(context, &request.loaded_model_ids) {
                result.status = -10;
            } else {
                result.status = -13; // The session rejected completion; loaded TXDs were rolled back.
            }
        }
    } else if !abort_loaded_txd_models(context, &request.loaded_model_ids) {
        result.status = -10;
    }

    let should_retry = (result.status == 0 || result.status == 3)
        && request.connection_generation == context.connection_generation.load(Ordering::Acquire);
    context
        .txd_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner())
        .finish(request, false, result);
    context.txd_load_queue_changed.notify_all();

    // A parse failure whose native rollback completed can safely return the
    // active transfer to the existing bounded download retry state machine.
    if should_retry {
        let adapter = context.adapter();
        if !adapter.is_null() {
            unsafe { custom_vehicle_adapter_retry_active_asset(adapter) };
        }
    }
}

fn process_pending_txd_slot_operation(context: &BridgeContext) -> bool {
    let request = {
        let mut operations = context
            .txd_slot_operations
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        operations.take()
    };
    let Some(request) = request else {
        return false;
    };

    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        execute_txd_slot_operation(context, request)
    }))
    .unwrap_or(TxdSlotOperationResult {
        kind: request.kind,
        custom_model_id: request.custom_model_id,
        status: -100,
        txd_pool_slot: -1,
        txd_resource_id: -1,
    });

    context
        .txd_slot_operations
        .lock()
        .unwrap_or_else(|error| error.into_inner())
        .complete(result);
    true
}

fn destroy_empty_vehicle_model_backend(context: &BridgeContext) -> bool {
    let backend = context.vehicle_model_backend.load(Ordering::Acquire);
    if backend.is_null() {
        return true;
    }

    if unsafe { custom_vehicle_native_vehicle_model_backend_size(backend) } != 0 {
        return false;
    }

    if unsafe { custom_vehicle_native_vehicle_model_backend_destroy(backend) } != 1 {
        return false;
    }

    context
        .vehicle_model_backend
        .store(ptr::null_mut(), Ordering::Release);
    true
}

fn destroy_empty_txd_slot_registry(context: &BridgeContext) -> bool {
    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    if registry.is_null() {
        return true;
    }

    if unsafe { custom_vehicle_native_txd_slot_registry_size(registry) } != 0 {
        return false;
    }

    if unsafe { custom_vehicle_native_txd_slot_registry_destroy(registry) } != 1 {
        return false;
    }

    context.txd_slot_registry.store(ptr::null_mut(), Ordering::Release);
    true
}

fn txd_slot_registry_can_shutdown(context: &BridgeContext) -> bool {
    let operations = context
        .txd_slot_operations
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    if operations.has_pending_work() {
        return false;
    }
    let txd_loads = context
        .txd_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    if txd_loads.has_pending_work() {
        return false;
    }
    drop(txd_loads);

    // Match clear_waiting_txd_loads lock order: TXD queue -> lifecycle -> DFF queue.
    // This avoids a shutdown/disconnect deadlock while both paths inspect owners.
    let lifecycle = context
        .vehicle_lifecycle
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    if lifecycle.has_pending_retirement() {
        return false;
    }

    let dff_queue = context
        .dff_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    if !dff_queue.assets.is_empty() || dff_queue.buffered_bytes != 0 {
        return false;
    }
    drop(dff_queue);
    drop(lifecycle);

    let backend = context.vehicle_model_backend.load(Ordering::Acquire);
    if !backend.is_null()
        && unsafe { custom_vehicle_native_vehicle_model_backend_size(backend) } != 0
    {
        return false;
    }

    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    registry.is_null()
        || unsafe { custom_vehicle_native_txd_slot_registry_size(registry) } == 0
}

impl BridgeContext {
    fn adapter(&self) -> *mut CustomVehicleAdapter {
        self.adapter.load(Ordering::Acquire)
    }

    fn pending_vehicle_queue(&self) -> *mut CustomVehiclePendingVehicleQueue {
        self.pending_vehicles.load(Ordering::Acquire)
    }

    fn clear_pending_vehicle_probe(&self) {
        self.pending_vehicle_base_exists_on_game_thread
            .store(false, Ordering::Release);
        self.pending_vehicle_id_on_game_thread
            .store(0, Ordering::Release);
        self.pending_vehicle_gta_handle_on_game_thread
            .store(-1, Ordering::Release);
        self.pending_vehicle_native_model_id_on_game_thread
            .store(-1, Ordering::Release);
        self.pending_vehicle_swap_preflight_status_on_game_thread
            .store(0, Ordering::Release);
        self.pending_vehicle_entity_vtable_on_game_thread
            .store(0, Ordering::Release);
        self.pending_vehicle_set_model_index_address_on_game_thread
            .store(0, Ordering::Release);
        self.pending_vehicle_delete_rw_object_address_on_game_thread
            .store(0, Ordering::Release);
        self.pending_vehicle_vehicle_type_on_game_thread
            .store(-1, Ordering::Release);
        self.pending_vehicle_dispatch_family_on_game_thread
            .store(0, Ordering::Release);
    }

    fn clear_pending_vehicles(&self) {
        let queue = self.pending_vehicle_queue();
        if !queue.is_null() {
            unsafe { custom_vehicle_pending_vehicle_queue_clear(queue) };
        }
        let bound_ids = self
            .bound_vehicles
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .clone();
        let mut removals = self
            .pending_vehicle_removals
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        for bound_vehicle in bound_ids {
            let _ = queue_vehicle_removal(&mut removals, bound_vehicle.vehicle_id);
        }
        self.pending_vehicle_count_on_game_thread
            .store(0, Ordering::Release);
        self.clear_pending_vehicle_probe();
    }

    fn clear_waiting_txd_loads(&self) {
        // Serialize session generation changes with all worker-side asset
        // completion calls. A stale download must never complete a new session's
        // active request, even when both sessions use the same checksum.
        let _completion_guard = self
            .session_completion
            .lock()
            .unwrap_or_else(|error| error.into_inner());

        let mut queue = self
            .txd_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner());

        // Move every lifecycle entry into the game-thread retirement queue
        // before clearing any downloaded buffers. A DFF may already be attached
        // even though its asset request is still retained for other shared models.
        self.vehicle_lifecycle
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .begin_retirement();

        // Advance the generation under the same lock used to publish loaded
        // models. This makes disconnect cleanup atomic with load completion.
        self.connection_generation.fetch_add(1, Ordering::AcqRel);
        queue.clear_waiting_for_lifecycle();

        self.dff_load_queue
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .clear_waiting();

        drop(queue);
        self.txd_load_queue_changed.notify_all();
        self.dff_load_queue_changed.notify_all();
    }
}

struct NativeTickCallbackContext {
    context: Weak<BridgeContext>,
    gta: GtaSaService,
    samp_pools: Option<SampPoolService>,
}

struct NativeTickRegistration {
    core: Core,
    subscription: SubscriptionId,
}

struct PluginState {
    context: Option<Arc<BridgeContext>>,
    subscriptions: Vec<Subscription>,
    workers: Vec<JoinHandle<()>>,
    native_tick: Option<NativeTickRegistration>,
    initializing: bool,
    shutting_down: bool,
}

impl PluginState {
    const fn new() -> Self {
        Self {
            context: None,
            subscriptions: Vec::new(),
            workers: Vec::new(),
            native_tick: None,
            initializing: false,
            shutting_down: false,
        }
    }
}

fn register_native_game_tick(context: &Arc<BridgeContext>) -> Option<NativeTickRegistration> {
    // The embedded SDK host is already loaded by initialize(); this newer facade
    // exposes the host-issued, callback-scoped GTA game-thread execution token.
    let host = Host::connect(Duration::from_secs(5)).ok()?;
    let core = host.core().ok()?;
    let mut gta = None;
    for attempt in 0..15 {
        match host.gta_sa_service() {
            Ok(service) => {
                gta = Some(service);
                break;
            }
            Err(ServiceError::NotReady) if attempt < 14 => {
                thread::sleep(Duration::from_millis(100));
            }
            Err(_) => return None,
        }
    }
    let gta = gta?;
    // Pool mappings are game-thread-refreshed owned state. They are optional if
    // the host does not publish the matching SA-MP pool service.
    let samp_pools = host.samp_pools().ok();

    // The host owns this callback context after successful registration and
    // calls the release callback only after in-flight tick callbacks drain.
    let callback_context = NativeTickCallbackContext {
        context: Arc::downgrade(context),
        gta,
        samp_pools,
    };
    let user_data = Box::into_raw(Box::new(callback_context)).cast::<c_void>();
    match unsafe {
        gta.register_tick(
            native_game_tick_callback,
            user_data,
            native_game_tick_release_callback,
        )
    } {
        Ok(subscription) => {
            context.native_tick_registered.store(true, Ordering::Release);
            Some(NativeTickRegistration { core, subscription })
        }
        Err(_) => {
            // Registration failed, so ownership never transferred to the host.
            unsafe { drop(Box::from_raw(user_data.cast::<NativeTickCallbackContext>())); }
            None
        }
    }
}

unsafe extern "system" fn native_game_tick_callback(
    user_data: *mut c_void,
    token: GameContextTokenV1,
) {
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        if user_data.is_null() || !token.is_valid() {
            return;
        }

        // Keep the native execution proof local to this callback. No token or
        // game-thread-only value is retained by the worker threads.
        let _game_context = unsafe { GameContext::from_raw(token) };
        let callback_context = unsafe { &*user_data.cast::<NativeTickCallbackContext>() };
        let Some(context) = callback_context.context.upgrade() else {
            return;
        };
        if context.stopping.load(Ordering::Acquire) {
            return;
        }

        // Invalidate the previous tick's vehicle probe before publishing a new snapshot.
        context.clear_pending_vehicle_probe();
        context.game_thread_tick_count.fetch_add(1, Ordering::Relaxed);

        // TXD pool reads are deferred from arbitrary callers to this verified
        // game-thread callback. Only one slot request can be pending at a time.
        let requested_txd_slot = context
            .txd_pool_slot_probe_request
            .swap(-1, Ordering::AcqRel);
        if is_valid_txd_pool_slot(requested_txd_slot) {
            let probe_result = unsafe {
                custom_vehicle_windows_native_is_txd_slot_vacant(requested_txd_slot)
            };
            context
                .txd_pool_slot_probe_result
                .store(probe_result, Ordering::Release);
        }

        // Detect a changed manifest generation before processing a new TXD
        // buffer for the same custom ID. Retire the previous native model/TXD
        // first; only a later tick may consume the replacement TXD request.
        if prepare_vehicle_manifest_generations(&context) {
            process_pending_vehicle_model_lifecycle(&context);
        } else {
            // Manual TXD allocation/release has priority. Otherwise parse at
            // most one verified TXD model on this game-thread callback.
            if !process_pending_txd_slot_operation(&context)
                && !process_pending_txd_cleanup(&context)
            {
                process_pending_txd_load(&context);
            }

            // Model-info/DFF activation runs after TXD processing so its asset
            // callback can observe a completed native TXD load in this tick.
            process_pending_vehicle_model_lifecycle(&context);
        }

        let queue = context.pending_vehicle_queue();
        if queue.is_null() {
            context
                .pending_vehicle_count_on_game_thread
                .store(0, Ordering::Release);
            context.clear_pending_vehicle_probe();
            return;
        }

        let pending = unsafe { custom_vehicle_pending_vehicle_queue_size(queue) };
        context
            .pending_vehicle_count_on_game_thread
            .store(pending, Ordering::Release);

        let Some(pool_service) = callback_context.samp_pools else {
            context.clear_pending_vehicle_probe();
            return;
        };

        // A vehicle-remove RPC is observed before the stock handler runs. Wait
        // until that vehicle no longer uses its leased custom slot before
        // releasing the generation token; a reused SA-MP ID is safe because a
        // newly spawned entity has the rewritten stock base model.
        let backend = context.vehicle_model_backend.load(Ordering::Acquire);
        let mut blocked_vehicle_id = None;
        let mut released_vehicle_ids = Vec::new();
        {
            let mut removals = context
                .pending_vehicle_removals
                .lock()
                .unwrap_or_else(|error| error.into_inner());
            if let Some(vehicle_id) = removals.front().copied() {
                if backend.is_null() {
                    blocked_vehicle_id = Some(vehicle_id);
                } else {
                    let mut binding = CustomVehicleVehicleModelBindingV1::default();
                    let found = unsafe {
                        custom_vehicle_native_vehicle_model_backend_find_vehicle_binding(
                            backend,
                            vehicle_id,
                            &mut binding,
                        )
                    } == 1;

                    if !found {
                        removals.pop_front();
                        released_vehicle_ids.push(vehicle_id);
                    } else {
                        let release_binding = || unsafe {
                            custom_vehicle_native_vehicle_model_backend_release_vehicle_binding(
                                backend,
                                &binding,
                            )
                        };

                        let saved_handle = context
                            .bound_vehicles
                            .lock()
                            .unwrap_or_else(|error| error.into_inner())
                            .iter()
                            .find(|bound| bound.vehicle_id == vehicle_id)
                            .map(|bound| bound.gta_vehicle_handle);
                        let vehicle_handle = match saved_handle {
                            Some(handle) => Ok(Some(handle)),
                            None => pool_service.vehicle_handle(vehicle_id),
                        };

                        match vehicle_handle {
                            Ok(None) => {
                                if release_binding() == 1 {
                                    removals.pop_front();
                                    released_vehicle_ids.push(vehicle_id);
                                } else {
                                    blocked_vehicle_id = Some(vehicle_id);
                                }
                            }
                            Err(_) => {
                                blocked_vehicle_id = Some(vehicle_id);
                            }
                            Ok(Some(handle)) => {
                                let exists = callback_context
                                    .gta
                                    .entity_exists(&_game_context, GTA_POOL_VEHICLE_V1, handle)
                                    .unwrap_or(false);
                                if !exists {
                                    if release_binding() == 1 {
                                        removals.pop_front();
                                        released_vehicle_ids.push(vehicle_id);
                                    } else {
                                        blocked_vehicle_id = Some(vehicle_id);
                                    }
                                } else {
                                    let mut current_model_id = -1;
                                    let read_status = unsafe {
                                        custom_vehicle_windows_native_read_vehicle_model_id(
                                            handle,
                                            &mut current_model_id,
                                        )
                                    };
                                    if read_status != 1
                                        || current_model_id == binding.native_model_slot
                                    {
                                        blocked_vehicle_id = Some(vehicle_id);
                                    } else if release_binding() == 1 {
                                        removals.pop_front();
                                        released_vehicle_ids.push(vehicle_id);
                                    } else {
                                        blocked_vehicle_id = Some(vehicle_id);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        if !released_vehicle_ids.is_empty() {
            let mut bound_ids = context
                .bound_vehicles
                .lock()
                .unwrap_or_else(|error| error.into_inner());
            bound_ids.retain(|bound| !released_vehicle_ids.contains(&bound.vehicle_id));
        }

        // Preserve per-vehicle remove-before-add ordering when the server reuses
        // an ID in the same network burst. Other vehicle IDs can still progress.
        let mut request = CustomVehicleStreamInVehicleV1::default();
        if unsafe { custom_vehicle_pending_vehicle_queue_peek(queue, &mut request) } != 1 {
            context.clear_pending_vehicle_probe();
            return;
        }
        if blocked_vehicle_id == Some(request.vehicle_id) {
            context.clear_pending_vehicle_probe();
            return;
        }

        let handle = match pool_service.vehicle_handle(request.vehicle_id) {
            Ok(Some(handle)) => handle,
            _ => {
                context.clear_pending_vehicle_probe();
                return;
            }
        };
        let exists = callback_context
            .gta
            .entity_exists(&_game_context, GTA_POOL_VEHICLE_V1, handle)
            .unwrap_or(false);
        if !exists {
            context.clear_pending_vehicle_probe();
            return;
        }

        // Resolve the SDK pool handle only after the SDK confirms the entity in
        // this game-thread scope. The native helper repeats the pool/type checks.
        let mut native_model_id = -1;
        if unsafe {
            custom_vehicle_windows_native_read_vehicle_model_id(handle, &mut native_model_id)
        } != 1
        {
            context.clear_pending_vehicle_probe();
            return;
        }

        let mut native_model_slot = -1;
        let backend = context.vehicle_model_backend.load(Ordering::Acquire);
        let model_slot_found = !backend.is_null()
            && unsafe {
                custom_vehicle_native_vehicle_model_backend_find(
                    backend,
                    request.custom_model_id,
                    &mut native_model_slot,
                )
            } == 1;

        let mut entity_vtable = 0u32;
        let mut set_model_index_address = 0u32;
        let mut delete_rw_object_address = 0u32;
        let mut vehicle_type = -1i32;
        let mut dispatch_family = 0u8;
        let preflight_status = if model_slot_found {
            unsafe {
                custom_vehicle_windows_native_preflight_vehicle_model_swap(
                    handle,
                    request.base_model_id,
                    request.custom_model_id,
                    native_model_slot,
                    &mut entity_vtable,
                    &mut set_model_index_address,
                    &mut delete_rw_object_address,
                    &mut vehicle_type,
                    &mut dispatch_family,
                )
            }
        } else {
            0 // Model clone/clump is not active yet; the queued stream-in can retry next tick.
        };

        context
            .pending_vehicle_id_on_game_thread
            .store(u32::from(request.vehicle_id), Ordering::Relaxed);
        context
            .pending_vehicle_gta_handle_on_game_thread
            .store(handle, Ordering::Relaxed);
        context
            .pending_vehicle_native_model_id_on_game_thread
            .store(native_model_id, Ordering::Relaxed);
        context
            .pending_vehicle_swap_preflight_status_on_game_thread
            .store(preflight_status, Ordering::Relaxed);
        context
            .pending_vehicle_entity_vtable_on_game_thread
            .store(entity_vtable, Ordering::Relaxed);
        context
            .pending_vehicle_set_model_index_address_on_game_thread
            .store(set_model_index_address, Ordering::Relaxed);
        context
            .pending_vehicle_delete_rw_object_address_on_game_thread
            .store(delete_rw_object_address, Ordering::Relaxed);
        context
            .pending_vehicle_vehicle_type_on_game_thread
            .store(vehicle_type, Ordering::Relaxed);
        context
            .pending_vehicle_dispatch_family_on_game_thread
            .store(u32::from(dispatch_family), Ordering::Relaxed);
        context
            .pending_vehicle_base_exists_on_game_thread
            .store(
                is_expected_base_vehicle_model(native_model_id, request.base_model_id),
                Ordering::Release,
            );

        if backend.is_null() {
            return;
        }
        let mut native_model_slot = -1;
        if unsafe {
            custom_vehicle_native_vehicle_model_backend_find(
                backend,
                request.custom_model_id,
                &mut native_model_slot,
            )
        } != 1
            || unsafe {
                custom_vehicle_native_vehicle_model_backend_is_active(
                    backend,
                    request.custom_model_id,
                )
            } != 1
        {
            // Asset/model lifecycle work is asynchronous; leave the copied
            // stream-in at the head of the queue until its native clump is ready.
            return;
        }

        let mut binding = CustomVehicleVehicleModelBindingV1::default();
        let bind_status = unsafe {
            custom_vehicle_native_vehicle_model_backend_bind_vehicle(
                backend,
                request.vehicle_id,
                request.custom_model_id,
                &mut binding,
            )
        };
        if bind_status != 1 && bind_status != 2 {
            // Another custom generation still owns this vehicle ID. The matching
            // remove RPC must release that lease before a new binding is allowed.
            return;
        }

        let swap_status = if native_model_id == native_model_slot {
            2 // The entity was already swapped; only its binding needed recovery.
        } else if native_model_id == request.base_model_id {
            unsafe {
                custom_vehicle_windows_native_set_vehicle_model_index(
                    handle,
                    request.base_model_id,
                    request.custom_model_id,
                    native_model_slot,
                )
            }
        } else {
            0 // Stale queue record: do not overwrite an unrelated vehicle model.
        };

        if swap_status == 1 || swap_status == 2 {
            {
                let mut bound_ids = context
                    .bound_vehicles
                    .lock()
                    .unwrap_or_else(|error| error.into_inner());
                if let Some(bound) = bound_ids
                    .iter_mut()
                    .find(|bound| bound.vehicle_id == request.vehicle_id)
                {
                    bound.gta_vehicle_handle = handle;
                } else {
                    bound_ids.push(BoundVehicleRecord {
                        vehicle_id: request.vehicle_id,
                        gta_vehicle_handle: handle,
                    });
                }
            }
            let mut popped = CustomVehicleStreamInVehicleV1::default();
            let pop_status =
                unsafe { custom_vehicle_pending_vehicle_queue_pop(queue, &mut popped) };
            if pop_status == 1 && popped.vehicle_id == request.vehicle_id {
                context
                    .pending_vehicle_count_on_game_thread
                    .store(
                        unsafe { custom_vehicle_pending_vehicle_queue_size(queue) },
                        Ordering::Release,
                    );
            }
            return;
        }

        if swap_status != -5 {
            // The native helper either left the base model intact or restored it.
            // Release the just-acquired lease so model retirement cannot be stuck.
            let released = unsafe {
                custom_vehicle_native_vehicle_model_backend_release_vehicle_binding(
                    backend,
                    &binding,
                )
            } == 1;
            if released {
                context
                    .bound_vehicles
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .retain(|bound| bound.vehicle_id != request.vehicle_id);
            }
            if swap_status == 0
                || swap_status == -1
                || swap_status == -2
                || swap_status == -3
                || swap_status == -4
                || swap_status == -6
            {
                let mut discarded = CustomVehicleStreamInVehicleV1::default();
                let _ = unsafe { custom_vehicle_pending_vehicle_queue_pop(queue, &mut discarded) };
            }
        } else {
            // Rollback could not be proven. Keep the binding lease and block model
            // retirement until a later vehicle-remove event confirms teardown.
            {
                let mut bound_ids = context
                    .bound_vehicles
                    .lock()
                    .unwrap_or_else(|error| error.into_inner());
                if let Some(bound) = bound_ids
                    .iter_mut()
                    .find(|bound| bound.vehicle_id == request.vehicle_id)
                {
                    bound.gta_vehicle_handle = handle;
                } else {
                    bound_ids.push(BoundVehicleRecord {
                        vehicle_id: request.vehicle_id,
                        gta_vehicle_handle: handle,
                    });
                }
            }
            let mut discarded = CustomVehicleStreamInVehicleV1::default();
            let _ = unsafe { custom_vehicle_pending_vehicle_queue_pop(queue, &mut discarded) };
        }
    }));
}

unsafe extern "system" fn native_game_tick_release_callback(user_data: *mut c_void) {
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        if user_data.is_null() {
            return;
        }

        let callback_context = unsafe { Box::from_raw(user_data.cast::<NativeTickCallbackContext>()) };
        if let Some(context) = callback_context.context.upgrade() {
            context.native_tick_registered.store(false, Ordering::Release);
            context.clear_pending_vehicle_probe();
        }
        // Dropping the Box releases the callback-owned weak reference.
    }));
}

fn drain_native_game_tick(
    registration: Option<NativeTickRegistration>,
) -> Result<(), NativeTickRegistration> {
    let Some(registration) = registration else {
        return Ok(());
    };

    match registration
        .core
        .unregister_and_wait(registration.subscription, Duration::from_secs(5))
    {
        Ok(()) => Ok(()),
        Err(_) => Err(registration),
    }
}


struct InitializationGuard;

impl Drop for InitializationGuard {
    fn drop(&mut self) {
        STATE
            .lock()
            .unwrap_or_else(|error| error.into_inner())
            .initializing = false;
        INITIALIZATION_FINISHED.notify_all();
    }
}

static STATE: Mutex<PluginState> = Mutex::new(PluginState::new());
static INITIALIZATION_FINISHED: Condvar = Condvar::new();

#[unsafe(no_mangle)]
unsafe extern "system" fn DllMain(
    instance: HINSTANCE,
    reason: u32,
    _reserved: *mut c_void,
) -> BOOL {
    match reason {
        DLL_PROCESS_ATTACH => {
            unsafe { DisableThreadLibraryCalls(instance) };
            let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
            state.initializing = true;
            state.shutting_down = false;
            drop(state);

            if thread::Builder::new()
                .name("openmp-custom-vehicle-init".into())
                .spawn(initialize)
                .is_err()
            {
                STATE
                    .lock()
                    .unwrap_or_else(|error| error.into_inner())
                    .initializing = false;
                INITIALIZATION_FINISHED.notify_all();
            }
        }
        DLL_PROCESS_DETACH => {}
        _ => {}
    }
    TRUE
}

fn initialize() {
    let _guard = InitializationGuard;

    // Load the embedded SDK host from a worker thread, never while Windows holds
    // the loader lock inside this plugin's DllMain.
    if !ensure_sdk_host_loaded() {
        return;
    }

    let samp = match Samp::connect(Duration::from_secs(30)) {
        Ok(samp) => samp,
        Err(_) => return,
    };

    // All six recognized SA-MP profiles expose RakClient packet/RPC hooks.
    // R2 and R4-2 use InitGame RPC observation because they lack direct game-state layouts.
    // Custom vehicles use RPC 220-227, leaving native DL artwork traffic untouched.
    let version = match samp.version() {
        Ok(version) if supports_network_version(version) => version,
        _ => return,
    };

    let pending_vehicles = unsafe { custom_vehicle_pending_vehicle_queue_create() };
    if pending_vehicles.is_null() {
        return;
    }

    // The portable registry owns the mapping; native TXD memory is touched only
    // by its callbacks from the verified game-thread tick.
    let txd_slot_registry = unsafe {
        custom_vehicle_native_txd_slot_registry_create(0, 4_999)
    };
    if txd_slot_registry.is_null() {
        unsafe {
            let _ = custom_vehicle_pending_vehicle_queue_destroy(pending_vehicles);
        }
        return;
    }

    let vehicle_model_backend = unsafe {
        custom_vehicle_native_vehicle_model_backend_create(612, 19_999)
    };
    if vehicle_model_backend.is_null() {
        unsafe {
            let _ = custom_vehicle_native_txd_slot_registry_destroy(txd_slot_registry);
            let _ = custom_vehicle_pending_vehicle_queue_destroy(pending_vehicles);
        }
        return;
    }

    let cache_root = cache_root();
    let (outgoing_tx, outgoing_rx) = mpsc::channel();
    let (download_tx, download_rx) = mpsc::channel();
    let (connection_events_tx, connection_events_rx) = mpsc::channel();
    let context = Arc::new(BridgeContext {
        adapter: AtomicPtr::new(ptr::null_mut()),
        vehicle_model_backend: AtomicPtr::new(vehicle_model_backend),
        dff_load_queue: Mutex::new(DffLoadQueueState::default()),
        dff_load_queue_changed: Condvar::new(),
        vehicle_lifecycle: Mutex::new(VehicleLifecycleState::default()),
        session_completion: Mutex::new(()),
        pending_vehicles: AtomicPtr::new(pending_vehicles),
        pending_vehicle_removals: Mutex::new(VecDeque::new()),
        bound_vehicles: Mutex::new(Vec::new()),
        txd_slot_registry: AtomicPtr::new(txd_slot_registry),
        txd_slot_operations: Mutex::new(TxdSlotOperationState::default()),
        txd_load_queue: Mutex::new(TxdLoadQueueState::default()),
        txd_load_queue_changed: Condvar::new(),
        connection_generation: AtomicU32::new(0),
        hooks_ready: AtomicBool::new(false),
        outgoing: outgoing_tx,
        downloads: download_tx,
        connection_events: connection_events_tx,
        cache_root,
        native_tick_registered: AtomicBool::new(false),
        game_thread_tick_count: AtomicU32::new(0),
        pending_vehicle_count_on_game_thread: AtomicUsize::new(0),
        pending_vehicle_base_exists_on_game_thread: AtomicBool::new(false),
        pending_vehicle_id_on_game_thread: AtomicU32::new(0),
        pending_vehicle_gta_handle_on_game_thread: AtomicI32::new(-1),
        pending_vehicle_native_model_id_on_game_thread: AtomicI32::new(-1),
        pending_vehicle_swap_preflight_status_on_game_thread: AtomicI32::new(0),
        pending_vehicle_entity_vtable_on_game_thread: AtomicU32::new(0),
        pending_vehicle_set_model_index_address_on_game_thread: AtomicU32::new(0),
        pending_vehicle_delete_rw_object_address_on_game_thread: AtomicU32::new(0),
        pending_vehicle_vehicle_type_on_game_thread: AtomicI32::new(-1),
        pending_vehicle_dispatch_family_on_game_thread: AtomicU32::new(0),
        txd_pool_slot_probe_request: AtomicI32::new(-1),
        txd_pool_slot_probe_result: AtomicI32::new(-1),
        stopping: AtomicBool::new(false),
    });

    let mut workers = Vec::new();

    let outgoing_context = Arc::clone(&context);
    let (outgoing_ready_tx, outgoing_ready_rx) = mpsc::sync_channel(1);
    match thread::Builder::new()
        .name("openmp-custom-vehicle-rpc-send".into())
        .spawn(move || {
            outgoing_worker(
                outgoing_context,
                outgoing_rx,
                connection_events_rx,
                version,
                outgoing_ready_tx,
            )
        })
    {
        Ok(worker) => workers.push(worker),
        Err(_) => {
            stop_workers(&context, workers);
            return;
        }
    }

    match outgoing_ready_rx.recv_timeout(Duration::from_secs(35)) {
        Ok(true) => {}
        _ => {
            stop_workers(&context, workers);
            return;
        }
    }

    let download_context = Arc::clone(&context);
    match thread::Builder::new()
        .name("openmp-custom-vehicle-download".into())
        .spawn(move || download_worker(download_context, download_rx))
    {
        Ok(worker) => workers.push(worker),
        Err(_) => {
            stop_workers(&context, workers);
            return;
        }
    }

    let callbacks = CustomVehicleCallbacksV1 {
        struct_size: std::mem::size_of::<CustomVehicleCallbacksV1>() as u32,
        abi_version: BRIDGE_ABI_VERSION,
        user_data: Arc::as_ptr(&context).cast_mut().cast(),
        send_rpc: Some(send_rpc_callback),
        begin_download: Some(begin_download_callback),
    };

    let adapter = unsafe { custom_vehicle_adapter_create(&callbacks) };
    if adapter.is_null() {
        stop_workers(&context, workers);
        return;
    }
    context.adapter.store(adapter, Ordering::Release);

    let rpc_context = Arc::clone(&context);
    let rpc_subscription = match samp.net().on_rpc(
        SampClientSdkDirection::Incoming,
        move |event| handle_server_rpc(&rpc_context, event),
    ) {
        Ok(subscription) => subscription,
        Err(_) => {
            cleanup_context(&context, Vec::new(), workers, None);
            return;
        }
    };

    let packet_context = Arc::clone(&context);
    let packet_subscription = match samp.net().on_packet(
        SampClientSdkDirection::Incoming,
        move |event| handle_server_packet(&packet_context, event),
    ) {
        Ok(subscription) => subscription,
        Err(_) => {
            cleanup_context(&context, vec![rpc_subscription], workers, None);
            return;
        }
    };
    let subscriptions = vec![rpc_subscription, packet_subscription];
    // Native tick registration is optional: unsupported GTA executables keep the
    // network/download path working, but never enable unverified native access.
    let native_tick = register_native_game_tick(&context);

    // The sender waits for InitGame (or a native game-state fallback on full profiles)
    // and both incoming hooks are installed before capability negotiation can begin.
    context.hooks_ready.store(true, Ordering::Release);

    let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    if state.shutting_down {
        drop(state);
        cleanup_context(&context, subscriptions, workers, native_tick);
        return;
    }
    state.context = Some(context);
    state.subscriptions = subscriptions;
    state.workers = workers;
    state.native_tick = native_tick;
}

fn is_custom_vehicle_rpc(rpc_id: u8) -> bool {
    matches!(rpc_id, 220 | 222 | 225 | 227)
}

fn handle_server_rpc(
    context: &BridgeContext,
    event: &mut samp_client_sdk::events::Event<'_>,
) -> SampClientSdkHookAction {
    let rpc_id = event.id();

    // RPC 139 (InitGame) is sent after the server has completed the SA-MP join handshake.
    // It is a lifecycle signal only; the original client still receives and parses it.
    if rpc_id == RPC_INIT_GAME {
        let _ = context.connection_events.send(ConnectionEvent::GameInitialized);
    }

    // Preserve native SA-MP and 0.3.DL RPCs exactly as received. Do not copy or
    // consume their bitstreams; the original game parser owns those packets.
    if rpc_id == RPC_WORLD_VEHICLE_ADD {
        return handle_world_vehicle_add(context, event);
    }
    if rpc_id == RPC_WORLD_VEHICLE_REMOVE {
        return handle_world_vehicle_remove(context, event);
    }

    if !is_custom_vehicle_rpc(rpc_id) {
        return SampClientSdkHookAction::Continue;
    }

    let bit_len = event.remaining_bits();
    if bit_len > MAX_RPC_BYTES.saturating_mul(8) || bit_len % 8 != 0 {
        return SampClientSdkHookAction::Continue;
    }

    if event.reset_read().is_err() {
        return SampClientSdkHookAction::Continue;
    }

    let payload = match event.read_bits(bit_len) {
        Ok(payload) => payload,
        Err(_) => {
            let _ = event.reset_read();
            return SampClientSdkHookAction::Continue;
        }
    };

    let adapter = context.adapter();
    if adapter.is_null() {
        let _ = event.reset_read();
        return SampClientSdkHookAction::Continue;
    }

    let payload_ptr = if payload.is_empty() {
        ptr::null()
    } else {
        payload.as_ptr()
    };
    // Only consume packets that the negotiated extension adapter positively claims.
    let disposition = unsafe {
        custom_vehicle_adapter_handle_server_rpc(
            adapter,
            rpc_id,
            payload_ptr,
            payload.len(),
        )
    };

    if disposition > 0 {
        SampClientSdkHookAction::Block
    } else {
        let _ = event.reset_read();
        SampClientSdkHookAction::Continue
    }
}

fn handle_world_vehicle_add(
    context: &BridgeContext,
    event: &mut samp_client_sdk::events::Event<'_>,
) -> SampClientSdkHookAction {
    // Stock RPC 164 is exactly 40 bytes of vehicle data plus 23 bytes of tuning.
    // Leave non-matching payloads to the original client parser unchanged.
    if event.reset_read().is_err() || event.remaining_bits() != STREAM_IN_VEHICLE_BITS {
        let _ = event.reset_read();
        return SampClientSdkHookAction::Continue;
    }

    let payload = match event.read_bits(STREAM_IN_VEHICLE_BITS) {
        Ok(payload) if payload.len() == 63 => payload,
        _ => {
            // A failed read may have advanced the callback-local cursor.
            let _ = event.reset_read();
            return SampClientSdkHookAction::Continue;
        }
    };

    // Model ID is the signed 32-bit value at byte offset 2 in the packed RPC.
    let model_id = i32::from_le_bytes([
        payload[2],
        payload[3],
        payload[4],
        payload[5],
    ]);
    if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID).contains(&model_id) {
        let _ = event.reset_read();
        return SampClientSdkHookAction::Continue;
    }

    let adapter = context.adapter();
    let queue = context.pending_vehicle_queue();
    if adapter.is_null() || queue.is_null() {
        return SampClientSdkHookAction::Block;
    }

    let payload_ptr = payload.as_ptr();
    let mut decoded = CustomVehicleStreamInVehicleV1::default();
    let decode_status = unsafe {
        custom_vehicle_adapter_decode_stream_in_vehicle(
            adapter,
            payload_ptr,
            payload.len(),
            &mut decoded,
        )
    };
    if !(1..=2).contains(&decode_status)
        || decoded.custom_model_id != model_id
        || !(400..=611).contains(&decoded.base_model_id)
    {
        // Unknown custom model IDs and malformed records must never reach stock
        // CreateVehicle, which indexes the native keep-loaded table by model - 400.
        return SampClientSdkHookAction::Block;
    }

    let mut rewritten = [0u8; 63];
    let mut rewritten_size = 0usize;
    let mut rewritten_custom_id = 0i32;
    let mut rewritten_base_id = 0i32;
    let rewrite_status = unsafe {
        custom_vehicle_adapter_rewrite_stream_in_vehicle(
            adapter,
            payload_ptr,
            payload.len(),
            rewritten.as_mut_ptr(),
            rewritten.len(),
            &mut rewritten_size,
            &mut rewritten_custom_id,
            &mut rewritten_base_id,
        )
    };
    if !(1..=2).contains(&rewrite_status)
        || rewritten_size != rewritten.len()
        || rewritten_custom_id != model_id
        || rewritten_base_id != decoded.base_model_id
    {
        return SampClientSdkHookAction::Block;
    }

    // Replace only the model ID with the compatible stock base ID. The stock
    // client therefore constructs a valid base vehicle while the copied custom
    // record waits for the native game-thread registration/swap stage.
    if event.replace_bits(&rewritten, STREAM_IN_VEHICLE_BITS).is_err()
        || event.reset_read().is_err()
    {
        return SampClientSdkHookAction::Block;
    }

    let queue_result = unsafe { custom_vehicle_pending_vehicle_queue_enqueue(queue, &decoded) };
    if queue_result <= 0 {
        // Do not allow a base-only vehicle to spawn when its custom handoff could
        // not be queued. A later server stream-in can retry after queue pressure clears.
        return SampClientSdkHookAction::Block;
    }

    SampClientSdkHookAction::Continue
}

fn queue_vehicle_removal(queue: &mut VecDeque<u16>, vehicle_id: u16) -> bool {
    if vehicle_id >= MAX_SAMP_VEHICLE_POOL_SIZE {
        return false;
    }
    if queue.contains(&vehicle_id) {
        return true;
    }
    if queue.len() >= usize::from(MAX_SAMP_VEHICLE_POOL_SIZE) {
        return false;
    }
    queue.push_back(vehicle_id);
    true
}

fn handle_world_vehicle_remove(
    context: &BridgeContext,
    event: &mut samp_client_sdk::events::Event<'_>,
) -> SampClientSdkHookAction {
    // RPC 165 carries a single 16-bit vehicle-pool ID. Cancellation is best-effort:
    // the stock remove handler always remains responsible for deleting the entity.
    if event.reset_read().is_ok() && event.remaining_bits() == 16 {
        if let Ok(payload) = event.read_bits(16) {
            if payload.len() == 2 {
                let vehicle_id = u16::from_le_bytes([payload[0], payload[1]]);
                let queue = context.pending_vehicle_queue();
                if !queue.is_null() {
                    unsafe { custom_vehicle_pending_vehicle_queue_cancel(queue, vehicle_id) };
                }
                let mut removals = context
                    .pending_vehicle_removals
                    .lock()
                    .unwrap_or_else(|error| error.into_inner());
                let _ = queue_vehicle_removal(&mut removals, vehicle_id);
            }
        }
    }
    let _ = event.reset_read();
    SampClientSdkHookAction::Continue
}

fn handle_server_packet(
    context: &BridgeContext,
    event: &mut samp_client_sdk::events::Event<'_>,
) -> SampClientSdkHookAction {
    if is_connection_termination_packet(event.id()) {
        let _ = context.connection_events.send(ConnectionEvent::Disconnected);
    }

    // Connection-control packets remain owned by the original RakClient parser.
    SampClientSdkHookAction::Continue
}

unsafe extern "C" fn send_rpc_callback(
    user_data: *mut c_void,
    rpc_id: u8,
    payload: *const u8,
    payload_size: usize,
) -> i32 {
    std::panic::catch_unwind(|| {
        if user_data.is_null()
            || (payload.is_null() && payload_size != 0)
            || payload_size > MAX_RPC_BYTES
        {
            return 0;
        }

        let context = unsafe { &*user_data.cast::<BridgeContext>() };
        if context.stopping.load(Ordering::Acquire) {
            return 0;
        }

        let bytes = if payload_size == 0 {
            Vec::new()
        } else {
            unsafe { slice::from_raw_parts(payload, payload_size) }.to_vec()
        };
        if context
            .outgoing
            .send(WorkerMessage::Job(OutgoingRpc {
                id: rpc_id,
                payload: bytes,
            }))
            .is_ok()
        {
            1
        } else {
            0
        }
    })
    .unwrap_or(0)
}

unsafe extern "C" fn begin_download_callback(
    user_data: *mut c_void,
    asset_type: u8,
    checksum: u32,
    expected_size: u32,
    url: *const u8,
    url_size: usize,
) -> i32 {
    std::panic::catch_unwind(|| {
        if user_data.is_null()
            || url.is_null()
            || url_size == 0
            || url_size > 255
            || expected_size == 0
            || expected_size as usize > MAX_ASSET_BYTES
            || (asset_type != 1 && asset_type != 2)
        {
            return 0;
        }

        let context = unsafe { &*user_data.cast::<BridgeContext>() };
        // Snapshot the session generation while serialized with disconnect
        // cleanup. A callback already in flight during reset is stamped with the
        // old generation and its worker result will be rejected.
        let _completion_guard = context
            .session_completion
            .lock()
            .unwrap_or_else(|error| error.into_inner());
        if context.stopping.load(Ordering::Acquire) {
            return 0;
        }
        let connection_generation = context.connection_generation.load(Ordering::Acquire);

        let url_bytes = unsafe { slice::from_raw_parts(url, url_size) };
        let Ok(url) = std::str::from_utf8(url_bytes) else {
            return 0;
        };

        if context
            .downloads
            .send(WorkerMessage::Job(DownloadJob {
                asset_type,
                checksum,
                expected_size,
                connection_generation,
                url: url.to_owned(),
            }))
            .is_ok()
        {
            1
        } else {
            0
        }
    })
    .unwrap_or(0)
}

fn complete_asset_for_generation(
    context: &BridgeContext,
    generation: u32,
    adapter: *mut CustomVehicleAdapter,
    asset_type: u8,
    checksum: u32,
    bytes: &[u8],
) -> bool {
    let _completion_guard = context
        .session_completion
        .lock()
        .unwrap_or_else(|error| error.into_inner());

    if adapter.is_null()
        || context.stopping.load(Ordering::Acquire)
        || context.connection_generation.load(Ordering::Acquire) != generation
    {
        return false;
    }

    (unsafe {
        custom_vehicle_adapter_complete_asset(
            adapter,
            asset_type,
            checksum,
            bytes.as_ptr(),
            bytes.len(),
        )
    }) != 0
}

fn matching_txd_model_ids(
    adapter: *mut CustomVehicleAdapter,
    checksum: u32,
    expected_size: u32,
) -> Vec<i32> {
    if adapter.is_null() {
        return Vec::new();
    }

    let model_count = unsafe { custom_vehicle_adapter_model_count(adapter) };
    let mut model_ids = Vec::new();
    for index in 0..model_count {
        let mut model = CustomVehicleModelRequestV1::default();
        if unsafe { custom_vehicle_adapter_copy_model(adapter, index, &mut model) } != 1 {
            continue;
        }
        if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
            .contains(&model.new_id)
            || model.txd_checksum != checksum
            || model.txd_size != expected_size
        {
            continue;
        }
        model_ids.push(model.new_id);
    }

    model_ids.sort_unstable();
    model_ids.dedup();
    model_ids
}

fn enqueue_verified_txd_load(
    context: &BridgeContext,
    job: &DownloadJob,
    bytes: Vec<u8>,
    model_ids: Vec<i32>,
) -> bool {
    if job.asset_type != ASSET_TYPE_TXD
        || job.expected_size == 0
        || bytes.len() != job.expected_size as usize
        || model_ids.is_empty()
        || !context.native_tick_registered.load(Ordering::Acquire)
        || context.stopping.load(Ordering::Acquire)
    {
        return false;
    }

    let byte_count = bytes.len();
    let retained_bytes = Arc::new(bytes);
    let request_generation = job.connection_generation;
    if context.connection_generation.load(Ordering::Acquire) != request_generation {
        return false;
    }
    let mut queue = context
        .txd_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner());

    loop {
        if context.stopping.load(Ordering::Acquire)
            || context.connection_generation.load(Ordering::Acquire) != request_generation
        {
            return false;
        }

        // Avoid loading the same model twice when its TXD is already resident
        // for this connection. This also prevents duplicate in-flight requests
        // from racing disconnect cleanup for the same native owner.
        let pending_models = model_ids
            .iter()
            .copied()
            .filter(|model_id| !queue.loaded_models.contains(model_id))
            .collect::<VecDeque<_>>();

        if pending_models.is_empty() {
            drop(queue);
            let adapter = context.adapter();
            return complete_asset_for_generation(
                context,
                request_generation,
                adapter,
                ASSET_TYPE_TXD,
                job.checksum,
                retained_bytes.as_slice(),
            );
        }

        if queue.contains_checksum(job.checksum, request_generation) {
            return true;
        }

        if queue.has_capacity_for(byte_count) {
            queue.enqueue(PendingTxdLoadRequest {
                checksum: job.checksum,
                expected_size: job.expected_size,
                connection_generation: request_generation,
                bytes: retained_bytes,
                model_ids: pending_models,
                loaded_model_ids: Vec::new(),
            });
            context.txd_load_queue_changed.notify_all();
            return true;
        }

        let (next_queue, _) = context
            .txd_load_queue_changed
            .wait_timeout(queue, Duration::from_millis(100))
            .unwrap_or_else(|error| error.into_inner());
        queue = next_queue;
    }
}

fn matching_dff_model_ids(
    adapter: *mut CustomVehicleAdapter,
    checksum: u32,
    expected_size: u32,
) -> Vec<i32> {
    if adapter.is_null() {
        return Vec::new();
    }

    let model_count = unsafe { custom_vehicle_adapter_model_count(adapter) };
    let mut model_ids = Vec::new();
    for index in 0..model_count {
        let mut model = CustomVehicleModelRequestV1::default();
        if unsafe { custom_vehicle_adapter_copy_model(adapter, index, &mut model) } != 1 {
            continue;
        }
        if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
            .contains(&model.new_id)
            || model.dff_checksum != checksum
            || model.dff_size != expected_size
        {
            continue;
        }
        model_ids.push(model.new_id);
    }

    model_ids.sort_unstable();
    model_ids.dedup();
    model_ids
}

fn enqueue_verified_dff_load(
    context: &BridgeContext,
    job: &DownloadJob,
    retained_bytes: Arc<Vec<u8>>,
    model_ids: Vec<i32>,
) -> bool {
    if job.asset_type != ASSET_TYPE_DFF
        || job.expected_size == 0
        || retained_bytes.len() != job.expected_size as usize
        || model_ids.is_empty()
        || !context.native_tick_registered.load(Ordering::Acquire)
        || context.stopping.load(Ordering::Acquire)
    {
        return false;
    }

    let byte_count = retained_bytes.len();
    let generation = job.connection_generation;
    if context.connection_generation.load(Ordering::Acquire) != generation {
        return false;
    }
    let mut queue = context
        .dff_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner());

    loop {
        if context.stopping.load(Ordering::Acquire)
            || context.connection_generation.load(Ordering::Acquire) != generation
        {
            return false;
        }

        if queue.assets.iter().any(|asset| {
            asset.checksum == job.checksum
                && asset.expected_size == job.expected_size
                && asset.connection_generation == generation
        }) {
            queue.enqueue(PendingDffAsset {
                checksum: job.checksum,
                expected_size: job.expected_size,
                connection_generation: generation,
                bytes: Arc::clone(&retained_bytes),
                model_ids: model_ids.clone(),
                attached_model_ids: Vec::new(),
            });
            drop(queue);
            context.dff_load_queue_changed.notify_all();
            return true;
        }

        if queue.has_capacity_for(byte_count) {
            queue.enqueue(PendingDffAsset {
                checksum: job.checksum,
                expected_size: job.expected_size,
                connection_generation: generation,
                bytes: retained_bytes,
                model_ids,
                attached_model_ids: Vec::new(),
            });
            drop(queue);
            context.dff_load_queue_changed.notify_all();
            return true;
        }

        let (next_queue, _) = context
            .dff_load_queue_changed
            .wait_timeout(queue, Duration::from_millis(100))
            .unwrap_or_else(|error| error.into_inner());
        queue = next_queue;
    }
}

fn outgoing_worker(
    context: Arc<BridgeContext>,
    receiver: Receiver<WorkerMessage<OutgoingRpc>>,
    connection_events: Receiver<ConnectionEvent>,
    version: SampClientSdkClientVersion,
    ready: mpsc::SyncSender<bool>,
) {
    let samp = match Samp::connect(Duration::from_secs(30)) {
        Ok(samp) => samp,
        Err(_) => {
            let _ = ready.send(false);
            return;
        }
    };

    if samp.version().ok() != Some(version) || !supports_network_version(version) {
        let _ = ready.send(false);
        return;
    }
    let _ = ready.send(true);

    let net = samp.net();
    let native_game_state = has_native_game_state(version);
    let mut session_active = false;
    let mut init_game_seen = false;
    let mut disconnect_latched = false;

    loop {
        match receiver.recv_timeout(Duration::from_millis(100)) {
            Ok(WorkerMessage::Shutdown) | Err(RecvTimeoutError::Disconnected) => break,
            Ok(WorkerMessage::Job(request)) => {
                if context.stopping.load(Ordering::Acquire) {
                    break;
                }

                let bit_len = request.payload.len().saturating_mul(8);
                if bit_len <= MAX_RPC_BYTES * 8 {
                    let sent = net
                        .send_rpc(request.id, &request.payload, bit_len)
                        .and_then(|mut receipt| receipt.wait(Duration::from_secs(10)));
                    if sent.is_err() {
                        let adapter = context.adapter();
                        if !adapter.is_null() {
                            match request.id {
                                RPC_REQUEST_DFF | RPC_REQUEST_TXD | RPC_FINISH_DOWNLOAD => unsafe {
                                    custom_vehicle_adapter_retry_active_asset(adapter);
                                },
                                RPC_CLIENT_SUPPORTS_VEHICLES => {
                                    // A failed capability send leaves the portable session pending.
                                    unsafe { custom_vehicle_adapter_end_connection(adapter) };
                                    session_active = false;
                                }
                                _ => {}
                            }
                        }
                    }
                }
            }
            Err(RecvTimeoutError::Timeout) => {}
        }

        while let Ok(event) = connection_events.try_recv() {
            match event {
                ConnectionEvent::GameInitialized => {
                    context.clear_pending_vehicles();
                    context.clear_waiting_txd_loads();
                    init_game_seen = true;
                    disconnect_latched = false;
                }
                ConnectionEvent::Disconnected => {
                    context.clear_pending_vehicles();
                    context.clear_waiting_txd_loads();
                    init_game_seen = false;
                    disconnect_latched = true;
                }
            }
        }

        if context.stopping.load(Ordering::Acquire) || !context.hooks_ready.load(Ordering::Acquire) {
            continue;
        }

        // Full native profiles additionally wait for state 14 (not pre-spawn state 15).
        // R2/R4-2 expose network hooks only, so their lifecycle is driven by InitGame/RakNet events.
        // The state fallback also supports loading this ASI after joining on full profiles.
        let connected = if disconnect_latched {
            false
        } else if native_game_state {
            samp.game_state()
                .map(|state| state == 14)
                .unwrap_or(init_game_seen)
        } else {
            init_game_seen
        };

        let adapter = context.adapter();
        if adapter.is_null() {
            continue;
        }

        if connected && !session_active {
            context.clear_pending_vehicles();
            if unsafe { custom_vehicle_adapter_begin_connection(adapter) } != 0 {
                session_active = true;
            }
        } else if !connected && session_active {
            context.clear_pending_vehicles();
            context.clear_waiting_txd_loads();
            unsafe { custom_vehicle_adapter_end_connection(adapter) };
            session_active = false;
        }
    }

    let adapter = context.adapter();
    if !adapter.is_null() && session_active {
        unsafe { custom_vehicle_adapter_end_connection(adapter) };
    }
}

fn download_worker(
    context: Arc<BridgeContext>,
    receiver: Receiver<WorkerMessage<DownloadJob>>,
) {
    // Match the local artwork server's User-Agent allow-list.
    let agent = ureq::AgentBuilder::new()
        .user_agent("SAMP/0.3")
        .timeout(Duration::from_secs(30))
        .build();

    while let Ok(message) = receiver.recv() {
        match message {
            WorkerMessage::Shutdown => break,
            WorkerMessage::Job(job) => {
                if context.stopping.load(Ordering::Acquire) {
                    break;
                }

                let mut completed = false;
                for attempt in 0..DOWNLOAD_ATTEMPTS {
                    match fetch_asset(&agent, &context.cache_root, &job) {
                        Ok(bytes) => {
                            let adapter = context.adapter();
                            if !adapter.is_null() {
                                if job.asset_type == ASSET_TYPE_TXD {
                                    // Retain the verified bytes until native parsing returns
                                    // on the game thread. RPC 226 is sent only after the load.
                                    let model_ids = matching_txd_model_ids(
                                        adapter,
                                        job.checksum,
                                        job.expected_size,
                                    );
                                    if enqueue_verified_txd_load(
                                        &context,
                                        &job,
                                        bytes,
                                        model_ids,
                                    ) {
                                        completed = true;
                                        break;
                                    }
                                } else if job.asset_type == ASSET_TYPE_DFF {
                                    // Retain the verified DFF bytes before RPC 226;
                                    // the native model lifecycle consumes them only
                                    // from the verified game-thread callback.
                                    let model_ids = matching_dff_model_ids(
                                        adapter,
                                        job.checksum,
                                        job.expected_size,
                                    );
                                    let retained_bytes = Arc::new(bytes);
                                    if enqueue_verified_dff_load(
                                        &context,
                                        &job,
                                        Arc::clone(&retained_bytes),
                                        model_ids,
                                    ) {
                                        let acknowledged = complete_asset_for_generation(
                                            &context,
                                            job.connection_generation,
                                            adapter,
                                            ASSET_TYPE_DFF,
                                            job.checksum,
                                            retained_bytes.as_slice(),
                                        );
                                        if acknowledged {
                                            completed = true;
                                            break;
                                        }

                                        let generation = context
                                            .connection_generation
                                            .load(Ordering::Acquire);
                                        context
                                            .dff_load_queue
                                            .lock()
                                            .unwrap_or_else(|error| error.into_inner())
                                            .remove_asset(job.checksum, generation);
                                        context.dff_load_queue_changed.notify_all();
                                    }
                                }
                            }
                        }
                        Err(_) => {}
                    }

                    if context.stopping.load(Ordering::Acquire) {
                        break;
                    }
                    thread::sleep(RETRY_DELAYS[attempt]);
                }

                if !completed && !context.stopping.load(Ordering::Acquire) {
                    let adapter = context.adapter();
                    if !adapter.is_null() {
                        unsafe { custom_vehicle_adapter_retry_active_asset(adapter) };
                    }
                }
            }
        }
    }
}

fn fetch_asset(
    agent: &ureq::Agent,
    cache_root: &Path,
    job: &DownloadJob,
) -> Result<Vec<u8>, String> {
    if job.expected_size == 0 || job.expected_size as usize > MAX_ASSET_BYTES {
        return Err("asset size exceeds the configured safety limit".into());
    }

    if let Some(cached) = read_verified_cache(cache_root, job) {
        return Ok(cached);
    }

    let response = agent
        .get(&job.url)
        .call()
        .map_err(|error| error.to_string())?;

    if let Some(content_length) = response.header("Content-Length") {
        let parsed = content_length
            .parse::<u64>()
            .map_err(|_| "invalid Content-Length".to_owned())?;
        if parsed != u64::from(job.expected_size) {
            return Err("HTTP Content-Length does not match the model manifest".into());
        }
    }

    let mut bytes = Vec::with_capacity(job.expected_size as usize);
    response
        .into_reader()
        .take(u64::from(job.expected_size) + 1)
        .read_to_end(&mut bytes)
        .map_err(|error| error.to_string())?;

    if bytes.len() != job.expected_size as usize || crc32(&bytes) != job.checksum {
        return Err("downloaded asset failed exact size or CRC32 verification".into());
    }

    store_verified_cache(cache_root, job, &bytes)
        .map_err(|error| format!("unable to store verified asset: {error}"))?;
    Ok(bytes)
}

fn cache_path(root: &Path, job: &DownloadJob) -> PathBuf {
    let (prefix, extension) = if job.asset_type == 1 {
        ("dff-", ".dff")
    } else {
        ("txd-", ".txd")
    };
    root.join(format!("{prefix}{:08x}{extension}", job.checksum))
}

fn read_verified_cache(root: &Path, job: &DownloadJob) -> Option<Vec<u8>> {
    // Resolve the cache root and entry first; never follow a cache symlink outside the root.
    let canonical_root = root.canonicalize().ok()?;
    let canonical_path = cache_path(root, job).canonicalize().ok()?;
    if !canonical_path.starts_with(&canonical_root) || !canonical_path.is_file() {
        return None;
    }

    let file = File::open(canonical_path).ok()?;
    if file.metadata().ok()?.len() != u64::from(job.expected_size) {
        return None;
    }

    let mut bytes = Vec::with_capacity(job.expected_size as usize);
    // Bound the read even if the cache file changes after the metadata check.
    file.take(u64::from(job.expected_size).saturating_add(1))
        .read_to_end(&mut bytes)
        .ok()?;
    (bytes.len() == job.expected_size as usize && crc32(&bytes) == job.checksum)
        .then_some(bytes)
}

fn store_verified_cache(root: &Path, job: &DownloadJob, bytes: &[u8]) -> std::io::Result<()> {
    if bytes.len() != job.expected_size as usize || crc32(bytes) != job.checksum {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "asset checksum or size mismatch",
        ));
    }

    fs::create_dir_all(root)?;
    let canonical_root = root.canonicalize()?;
    let destination = cache_path(&canonical_root, job);

    if read_verified_cache(&canonical_root, job).is_some() {
        return Ok(());
    }

    // Remove the link itself, not a path resolved through an existing symlink.
    match fs::symlink_metadata(&destination) {
        Ok(_) => fs::remove_file(&destination)?,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
        Err(error) => return Err(error),
    }

    let temporary = destination.with_extension(match job.asset_type {
        1 => "dff.part",
        _ => "txd.part",
    });
    match fs::symlink_metadata(&temporary) {
        Ok(_) => fs::remove_file(&temporary)?,
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
        Err(error) => return Err(error),
    }

    let mut file = OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&temporary)?;
    file.write_all(bytes)?;
    file.sync_all()?;
    drop(file);

    let canonical_temporary = temporary.canonicalize()?;
    if !canonical_temporary.starts_with(&canonical_root) || !canonical_temporary.is_file() {
        let _ = fs::remove_file(&temporary);
        return Err(std::io::Error::new(
            std::io::ErrorKind::PermissionDenied,
            "temporary cache path escaped the configured cache root",
        ));
    }

    let mut persisted = Vec::with_capacity(job.expected_size as usize);
    File::open(canonical_temporary)?
        .take(u64::from(job.expected_size).saturating_add(1))
        .read_to_end(&mut persisted)?;
    if persisted.len() != job.expected_size as usize || crc32(&persisted) != job.checksum {
        fs::remove_file(&temporary)?;
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "persisted cache bytes failed verification",
        ));
    }

    fs::rename(&temporary, &destination)?;
    if read_verified_cache(&canonical_root, job).is_none() {
        let _ = fs::remove_file(&destination);
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "final cache entry failed path, size, or CRC32 verification",
        ));
    }
    Ok(())
}

fn crc32(bytes: &[u8]) -> u32 {
    let mut crc = 0xFFFF_FFFFu32;
    for byte in bytes {
        crc ^= u32::from(*byte);
        for _ in 0..8 {
            let mask = 0u32.wrapping_sub(crc & 1);
            crc = (crc >> 1) ^ (0xEDB8_8320 & mask);
        }
    }
    !crc
}

fn cache_root() -> PathBuf {
    let base = std::env::var_os("LOCALAPPDATA")
        .map(PathBuf::from)
        .or_else(|| std::env::current_dir().ok())
        .unwrap_or_else(std::env::temp_dir);
    base.join("open.mp").join("custom-vehicle")
}

fn ensure_sdk_host_loaded() -> bool {
    let _guard = SDK_HOST_LOAD_LOCK
        .lock()
        .unwrap_or_else(|error| error.into_inner());

    // Reuse a host installed by another compatible plugin rather than loading a second copy.
    let existing = unsafe { GetModuleHandleA(c"samp_client_sdk.asi".as_ptr().cast()) };
    if !existing.is_null() {
        SDK_HOST_MODULE.store(existing.cast(), Ordering::Release);
        return true;
    }

    let Some(host_path) = write_embedded_sdk_host() else {
        return false;
    };
    let mut wide_path: Vec<u16> = host_path.as_os_str().encode_wide().collect();
    wide_path.push(0);

    // LoadLibrary invokes the SDK host's DllMain after this initialization worker
    // has left our own DllMain/loader-lock path.
    let module = unsafe { LoadLibraryW(wide_path.as_ptr()) };
    if module.is_null() {
        return false;
    }

    // Intentionally keep one loader reference for the rest of the process. Other ASI
    // plugins may use the shared SDK host after this adapter shuts down.
    SDK_HOST_MODULE.store(module.cast(), Ordering::Release);
    true
}

fn write_embedded_sdk_host() -> Option<PathBuf> {
    if EMBEDDED_SDK_HOST.is_empty() {
        return None;
    }

    let directory = cache_root().join("sdk-host");
    fs::create_dir_all(&directory).ok()?;
    let canonical_root = directory.canonicalize().ok()?;
    let destination = canonical_root.join("samp_client_sdk.asi");

    match fs::symlink_metadata(&destination) {
        Ok(metadata) => {
            if metadata.file_type().is_symlink() || !metadata.is_file() {
                return None;
            }
            if fs::read(&destination).ok()?.as_slice() == EMBEDDED_SDK_HOST {
                return Some(destination);
            }
            if let Err(error) = fs::remove_file(&destination) {
                // Another process may have replaced the stale entry after our read.
                if error.kind() != std::io::ErrorKind::NotFound {
                    return None;
                }
            }
        }
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
        Err(_) => return None,
    }

    let temporary = canonical_root.join(format!(
        "samp_client_sdk.{}.tmp",
        std::process::id()
    ));
    match fs::symlink_metadata(&temporary) {
        Ok(metadata) => {
            if metadata.file_type().is_symlink() || !metadata.is_file() {
                return None;
            }
            fs::remove_file(&temporary).ok()?;
        }
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
        Err(_) => return None,
    }

    let write_result = (|| -> std::io::Result<()> {
        let mut file = OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&temporary)?;
        file.write_all(EMBEDDED_SDK_HOST)?;
        file.sync_all()?;
        drop(file);

        let canonical_temporary = temporary.canonicalize()?;
        if !canonical_temporary.starts_with(&canonical_root) || !canonical_temporary.is_file() {
            return Err(std::io::Error::new(
                std::io::ErrorKind::PermissionDenied,
                "embedded SDK host temporary path escaped its cache directory",
            ));
        }
        fs::rename(&temporary, &destination)?;

        let persisted = fs::read(&destination)?;
        if persisted.as_slice() != EMBEDDED_SDK_HOST {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "persisted SDK host differs from the embedded payload",
            ));
        }
        Ok(())
    })();

    if write_result.is_err() {
        let _ = fs::remove_file(&temporary);

        // A different GTA process may have won the atomic rename. Reuse its file
        // only after verifying the complete payload; never delete another process's
        // successful cache entry when our own rename loses the race.
        let existing_matches = fs::read(&destination)
            .map(|bytes| bytes.as_slice() == EMBEDDED_SDK_HOST)
            .unwrap_or(false);
        return existing_matches.then_some(destination);
    }

    Some(destination)
}

fn stop_workers(
    context: &BridgeContext,
    workers: Vec<JoinHandle<()>>,
) {
    context.stopping.store(true, Ordering::Release);
    context.txd_load_queue_changed.notify_all();
    context.dff_load_queue_changed.notify_all();
    let _ = context.outgoing.send(WorkerMessage::Shutdown);
    let _ = context.downloads.send(WorkerMessage::Shutdown);
    for worker in workers {
        let _ = worker.join();
    }

    // No native model-info clone or TXD registry slot may survive normal
    // teardown. The shutdown guard checks both owners are empty first.
    let _ = destroy_empty_vehicle_model_backend(context);
    let _ = destroy_empty_txd_slot_registry(context);

    let adapter = context.adapter.swap(ptr::null_mut(), Ordering::AcqRel);
    if !adapter.is_null() {
        unsafe {
            custom_vehicle_adapter_end_connection(adapter);
            custom_vehicle_adapter_destroy(adapter);
        }
    }

    let queue = context
        .pending_vehicles
        .swap(ptr::null_mut(), Ordering::AcqRel);
    if !queue.is_null() {
        unsafe {
            custom_vehicle_pending_vehicle_queue_clear(queue);
            let _ = custom_vehicle_pending_vehicle_queue_destroy(queue);
        }
    }
}

fn drain_subscriptions(
    subscriptions: Vec<Subscription>,
) -> Result<(), Vec<Subscription>> {
    let mut undrained = Vec::new();
    for subscription in subscriptions {
        if let Err(error) = subscription.unregister_and_wait() {
            // The SDK returns ownership when synchronized removal fails; retain it for retry.
            undrained.push(error.into_subscription());
        }
    }

    if undrained.is_empty() {
        Ok(())
    } else {
        Err(undrained)
    }
}

fn cleanup_context(
    context: &Arc<BridgeContext>,
    subscriptions: Vec<Subscription>,
    workers: Vec<JoinHandle<()>>,
    native_tick: Option<NativeTickRegistration>,
) {
    context.stopping.store(true, Ordering::Release);
    context.txd_load_queue_changed.notify_all();
    context.dff_load_queue_changed.notify_all();
    if let Err(native_tick) = drain_native_game_tick(native_tick) {
        // Retain the context and callback registration if an in-flight game tick
        // could not be drained. Freeing user_data here would create a use-after-free.
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(Arc::clone(context));
        state.subscriptions = subscriptions;
        state.workers = workers;
        state.native_tick = Some(native_tick);
        return;
    }

    if let Err(subscriptions) = drain_subscriptions(subscriptions) {
        // Retain every callback dependency until a later shutdown can drain active hooks.
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(Arc::clone(context));
        state.subscriptions = subscriptions;
        state.workers = workers;
        state.native_tick = None;
        return;
    }

    if !destroy_empty_vehicle_model_backend(context) {
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(Arc::clone(context));
        state.subscriptions = Vec::new();
        state.workers = workers;
        state.native_tick = None;
        return;
    }

    if !destroy_empty_txd_slot_registry(context) {
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(Arc::clone(context));
        // All subscriptions were successfully drained above; their ownership
        // was consumed, so retain an empty list for a later cleanup retry.
        state.subscriptions = Vec::new();
        state.workers = workers;
        state.native_tick = None;
        return;
    }

    stop_workers(context, workers);
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_Shutdown() -> BOOL {
    let (context, subscriptions, workers, native_tick) = {
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.shutting_down = true;
        while state.initializing {
            state = INITIALIZATION_FINISHED
                .wait(state)
                .unwrap_or_else(|error| error.into_inner());
        }

        // Refuse unload while a queued operation or native TXD mapping remains.
        // The caller can retire/release the mapping and retry shutdown afterwards.
        if state
            .context
            .as_ref()
            .is_some_and(|context| !txd_slot_registry_can_shutdown(context))
        {
            state.shutting_down = false;
            return 0;
        }

        (
            state.context.take(),
            std::mem::take(&mut state.subscriptions),
            std::mem::take(&mut state.workers),
            state.native_tick.take(),
        )
    };

    let Some(context) = context else {
        return TRUE;
    };
    context.stopping.store(true, Ordering::Release);
    context.txd_load_queue_changed.notify_all();
    context.dff_load_queue_changed.notify_all();

    if let Err(native_tick) = drain_native_game_tick(native_tick) {
        // Keep the callback context alive when a game-thread callback is still in flight.
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(context);
        state.subscriptions = subscriptions;
        state.workers = workers;
        state.native_tick = Some(native_tick);
        return 0;
    }

    if let Err(subscriptions) = drain_subscriptions(subscriptions) {
        // Keep the adapter, callback context, and workers alive if any hook may still be active.
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(context);
        state.subscriptions = subscriptions;
        state.workers = workers;
        state.native_tick = None;
        return 0;
    }

    if !destroy_empty_vehicle_model_backend(&context) {
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(context);
        state.subscriptions = Vec::new();
        state.workers = workers;
        state.native_tick = None;
        return 0;
    }

    if !destroy_empty_txd_slot_registry(&context) {
        let mut state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        state.context = Some(context);
        state.subscriptions = Vec::new();
        state.workers = workers;
        state.native_tick = None;
        return 0;
    }

    stop_workers(&context, workers);
    TRUE
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_GameThreadCallbackRegistered() -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    if context.native_tick_registered.load(Ordering::Acquire) {
        1
    } else {
        0
    }
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_GameThreadTickCount() -> u32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.game_thread_tick_count.load(Ordering::Acquire))
        .unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleCountOnGameThread() -> usize {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| {
            context
                .pending_vehicle_count_on_game_thread
                .load(Ordering::Acquire)
        })
        .unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleBaseExistsOnGameThread() -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| {
            if context.pending_vehicle_base_exists_on_game_thread.load(Ordering::Acquire) {
                1
            } else {
                0
            }
        })
        .unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleIdOnGameThread() -> u32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_id_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(0)
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleGtaHandleOnGameThread() -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_gta_handle_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(-1)
}

/// Returns the model ID currently assigned to the probed GTA vehicle, or -1.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleModelIdOnGameThread() -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_native_model_id_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(-1)
}

/// Returns the read-only live-vehicle model-swap preflight status.
/// 1 means dispatch/type/clone ownership checks passed; 0 means pending or
/// incompatible; negative values report invalid input, unsafe memory, or
/// native ownership mismatch. This function never changes the vehicle model.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleSwapPreflightStatusOnGameThread() -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| {
            context
                .pending_vehicle_swap_preflight_status_on_game_thread
                .load(Ordering::Acquire)
        })
        .unwrap_or(0)
}

/// Returns the exact GTA SA 1.0 US vehicle vtable address from the latest preflight.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleEntityVTableOnGameThread() -> u32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_entity_vtable_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(0)
}

/// Returns the verified SetModelIndex function address; this is diagnostic only.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleSetModelIndexAddressOnGameThread() -> u32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_set_model_index_address_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(0)
}

/// Returns the verified DeleteRwObject function address; this is diagnostic only.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleDeleteRwObjectAddressOnGameThread() -> u32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_delete_rw_object_address_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(0)
}

/// Returns the matching CVehicleModelInfo vehicle type from the preflight, or -1.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleTypeOnGameThread() -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_vehicle_type_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(-1)
}

/// Returns the verified dispatch family (0 unknown, 1 automobile, 2 bike,
/// 3 boat, 4 train) from the latest read-only preflight.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleDispatchFamilyOnGameThread() -> u32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.pending_vehicle_dispatch_family_on_game_thread.load(Ordering::Acquire))
        .unwrap_or(0)
}

/// Queues a read-only CTxdPool/CStreamingInfo vacancy probe for the next game tick.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_RequestTxdPoolSlotProbe(slot: i32) -> i32 {
    if !is_valid_txd_pool_slot(slot) {
        return 0;
    }

    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    if context.stopping.load(Ordering::Acquire)
        || !context.native_tick_registered.load(Ordering::Acquire)
    {
        return 0;
    }

    // Clear a previous result before publishing a new request. The single-slot
    // CAS prevents concurrent callers from overwriting an unprocessed request.
    context.txd_pool_slot_probe_result.store(-1, Ordering::Release);
    context
        .txd_pool_slot_probe_request
        .compare_exchange(-1, slot, Ordering::AcqRel, Ordering::Acquire)
        .map(|_| 1)
        .unwrap_or(0)
}

/// Returns the last TXD slot probe result, or -1 while no result is available.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_TxdPoolSlotProbeResult() -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| context.txd_pool_slot_probe_result.load(Ordering::Acquire))
        .unwrap_or(-1)
}

/// Queue one native TXD slot reservation for the next verified game-thread tick.
/// Returns 1 when queued, 0 when busy/unavailable, or -1 for an invalid model ID.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_RequestTxdSlotAllocation(
    custom_model_id: i32,
) -> i32 {
    if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
        .contains(&custom_model_id)
    {
        return -1;
    }

    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    if state.shutting_down {
        return 0;
    }
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    if context.stopping.load(Ordering::Acquire)
        || !context.native_tick_registered.load(Ordering::Acquire)
        || context.txd_slot_registry.load(Ordering::Acquire).is_null()
    {
        return 0;
    }

    let mut operations = context
        .txd_slot_operations
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    if operations.enqueue(TxdSlotOperationRequest {
        kind: TxdSlotOperationKind::Allocate,
        custom_model_id,
    })
    {
        1
    } else {
        0
    }
}

/// Queue retirement/release of a TXD slot previously reserved for this model.
/// The native release succeeds only after its dictionary and streaming record
/// are fully vacant. Returns 1 when queued, 0 when busy/unavailable, or -1 invalid.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_RequestTxdSlotRelease(
    custom_model_id: i32,
) -> i32 {
    if !(MIN_CUSTOM_VEHICLE_MODEL_ID..=MAX_CUSTOM_VEHICLE_MODEL_ID)
        .contains(&custom_model_id)
    {
        return -1;
    }

    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    if state.shutting_down {
        return 0;
    }
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    if context.stopping.load(Ordering::Acquire)
        || !context.native_tick_registered.load(Ordering::Acquire)
        || context.txd_slot_registry.load(Ordering::Acquire).is_null()
    {
        return 0;
    }

    let mut operations = context
        .txd_slot_operations
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    if operations.enqueue(TxdSlotOperationRequest {
        kind: TxdSlotOperationKind::Release,
        custom_model_id,
    })
    {
        1
    } else {
        0
    }
}

/// Read the last completed TXD operation. Returns 1 with all outputs written,
/// 0 while there is no completed result, or -1 for null output pointers.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn CustomVehicleWindows_TxdSlotOperationResult(
    operation_kind: *mut i32,
    custom_model_id: *mut i32,
    status: *mut i32,
    txd_pool_slot: *mut i32,
    txd_resource_id: *mut i32,
) -> i32 {
    if operation_kind.is_null()
        || custom_model_id.is_null()
        || status.is_null()
        || txd_pool_slot.is_null()
        || txd_resource_id.is_null()
    {
        return -1;
    }

    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    let operations = context
        .txd_slot_operations
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    let Some(result) = operations.result else {
        return 0;
    };

    unsafe {
        *operation_kind = match result.kind {
            TxdSlotOperationKind::Allocate => 1,
            TxdSlotOperationKind::Release => 2,
        };
        *custom_model_id = result.custom_model_id;
        *status = result.status;
        *txd_pool_slot = result.txd_pool_slot;
        *txd_resource_id = result.txd_resource_id;
    }
    1
}

/// Number of currently reserved native TXD pool slots in the portable registry.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_TxdSlotRegistrySize() -> usize {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    let registry = context.txd_slot_registry.load(Ordering::Acquire);
    if registry.is_null() {
        return 0;
    }
    unsafe { custom_vehicle_native_txd_slot_registry_size(registry) }
}

/// Number of verified TXD transfers awaiting game-thread parsing, including the active item.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_TxdLoadQueueSize() -> usize {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    state
        .context
        .as_ref()
        .map(|context| {
            context
                .txd_load_queue
                .lock()
                .unwrap_or_else(|error| error.into_inner())
                .pending_count()
        })
        .unwrap_or(0)
}

/// Read the last TXD load result. Returns 1 when outputs are written, 0 when none exists.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn CustomVehicleWindows_TxdLoadOperationResult(
    checksum: *mut u32,
    custom_model_id: *mut i32,
    status: *mut i32,
    txd_pool_slot: *mut i32,
    txd_resource_id: *mut i32,
) -> i32 {
    if checksum.is_null()
        || custom_model_id.is_null()
        || status.is_null()
        || txd_pool_slot.is_null()
        || txd_resource_id.is_null()
    {
        return -1;
    }

    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    let queue = context
        .txd_load_queue
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    let Some(result) = queue.result else {
        return 0;
    };

    unsafe {
        *checksum = result.checksum;
        *custom_model_id = result.custom_model_id;
        *status = result.status;
        *txd_pool_slot = result.txd_pool_slot;
        *txd_resource_id = result.txd_resource_id;
    }
    1
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_ModelCount() -> usize {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    let adapter = context.adapter();
    if adapter.is_null() {
        return 0;
    }
    unsafe { custom_vehicle_adapter_model_count(adapter) }
}

#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_CopyModel(
    index: usize,
    output: *mut CustomVehicleModelRequestV1,
) -> i32 {
    if output.is_null() {
        return 0;
    }

    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    let adapter = context.adapter();
    if adapter.is_null() {
        return 0;
    }
    unsafe { custom_vehicle_adapter_copy_model(adapter, index, output) }
}


/// Decode one server RPC 164 payload for the native vehicle backend.
///
/// Returns -1 for malformed/unknown custom models, 0 for a stock vehicle,
/// 1 for a registered custom model whose DFF/TXD are ready, or 2 while assets
/// are still pending. The output is not modified on error.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn CustomVehicleWindows_DecodeStreamInVehicle(
    payload: *const u8,
    payload_size: usize,
    output: *mut CustomVehicleStreamInVehicleV1,
) -> i32 {
    if payload.is_null() || output.is_null() || payload_size == 0 || payload_size > MAX_RPC_BYTES {
        return -1;
    }

    std::panic::catch_unwind(|| {
        let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        let Some(context) = state.context.as_ref() else {
            return -1;
        };
        let adapter = context.adapter();
        if adapter.is_null() {
            return -1;
        }

        unsafe {
            custom_vehicle_adapter_decode_stream_in_vehicle(
                adapter,
                payload,
                payload_size,
                output,
            )
        }
    })
    .unwrap_or(-1)
}

/// Prepare one exact server RPC 164 payload for the stock vehicle handler.
///
/// Returns -1 for invalid/unknown custom models or an inactive adapter, 0 for a
/// stock vehicle (no output is written), 1 for a registered model with verified
/// DFF/TXD assets, and 2 for a registered model whose assets are still pending.
/// For custom models, only the four-byte model ID field is rewritten to its
/// compatible base vehicle ID. The caller remains responsible for scheduling
/// native model registration and applying it on the verified game thread.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn CustomVehicleWindows_RewriteStreamInVehicle(
    payload: *const u8,
    payload_size: usize,
    output: *mut u8,
    output_capacity: usize,
    output_size: *mut usize,
    custom_model_id: *mut i32,
    base_model_id: *mut i32,
) -> i32 {
    if payload.is_null()
        || output.is_null()
        || output_size.is_null()
        || custom_model_id.is_null()
        || base_model_id.is_null()
        || payload_size == 0
        || payload_size > MAX_RPC_BYTES
    {
        return -1;
    }

    std::panic::catch_unwind(|| {
        let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        let Some(context) = state.context.as_ref() else {
            return -1;
        };
        let adapter = context.adapter();
        if adapter.is_null() {
            return -1;
        }

        unsafe {
            custom_vehicle_adapter_rewrite_stream_in_vehicle(
                adapter,
                payload,
                payload_size,
                output,
                output_capacity,
                output_size,
                custom_model_id,
                base_model_id,
            )
        }
    })
    .unwrap_or(-1)
}

/// Check whether both assets for a registered custom vehicle have been
/// verified locally and acknowledged by the server.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_IsModelReady(custom_model_id: i32) -> i32 {
    std::panic::catch_unwind(|| {
        let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        let Some(context) = state.context.as_ref() else {
            return 0;
        };
        let adapter = context.adapter();
        if adapter.is_null() {
            return 0;
        }
        unsafe { custom_vehicle_adapter_is_model_ready(adapter, custom_model_id) }
    })
    .unwrap_or(0)
}

/// Number of copied custom vehicle stream-in records waiting for game-thread work.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_PendingVehicleCount() -> usize {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    let queue = context.pending_vehicle_queue();
    if queue.is_null() {
        return 0;
    }
    unsafe { custom_vehicle_pending_vehicle_queue_size(queue) }
}

/// Pop one copied stream-in record. Call only from the verified GTA game thread.
#[unsafe(no_mangle)]
pub unsafe extern "system" fn CustomVehicleWindows_PopPendingVehicle(
    output: *mut CustomVehicleStreamInVehicleV1,
) -> i32 {
    if output.is_null() {
        return -1;
    }

    std::panic::catch_unwind(|| {
        let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
        let Some(context) = state.context.as_ref() else {
            return -1;
        };
        if context.native_tick_registered.load(Ordering::Acquire) {
            return 0; // The integrated game-thread consumer owns this queue.
        }
        let queue = context.pending_vehicle_queue();
        if queue.is_null() {
            return -1;
        }
        unsafe { custom_vehicle_pending_vehicle_queue_pop(queue, output) }
    })
    .unwrap_or(-1)
}

/// Cancel a not-yet-popped stream-in record by SA-MP vehicle-pool ID.
#[unsafe(no_mangle)]
pub extern "system" fn CustomVehicleWindows_CancelPendingVehicle(vehicle_id: u16) -> i32 {
    let state = STATE.lock().unwrap_or_else(|error| error.into_inner());
    let Some(context) = state.context.as_ref() else {
        return 0;
    };
    if context.native_tick_registered.load(Ordering::Acquire) {
        return 0; // The integrated game-thread consumer owns this queue.
    }
    let queue = context.pending_vehicle_queue();
    if queue.is_null() {
        return 0;
    }
    unsafe { custom_vehicle_pending_vehicle_queue_cancel(queue, vehicle_id) }
}

#[cfg(test)]
mod tests {
    use super::{
        cache_path, crc32, is_expected_base_vehicle_model, is_valid_txd_pool_slot,
        queue_vehicle_removal, MAX_SAMP_VEHICLE_POOL_SIZE,
        normalize_native_txd_slot_vacancy, DffLoadQueueState, PendingDffAsset,
        PendingTxdCleanup, PendingTxdLoadRequest, TxdLoadOperationResult,
        TxdLoadQueueState, TxdSlotOperationKind,
        TxdSlotOperationRequest, TxdSlotOperationResult, TxdSlotOperationState,
        VehicleLifecycleState,
        MAX_PENDING_TXD_LOAD_BYTES, custom_vehicle_pending_vehicle_queue_cancel,
        custom_vehicle_pending_vehicle_queue_clear, custom_vehicle_pending_vehicle_queue_create,
        custom_vehicle_pending_vehicle_queue_destroy, custom_vehicle_pending_vehicle_queue_enqueue,
        custom_vehicle_pending_vehicle_queue_pop, custom_vehicle_pending_vehicle_queue_size,
        is_connection_termination_packet, is_custom_vehicle_rpc, read_verified_cache,
        store_verified_cache, CustomVehicleModelRequestV1, CustomVehicleStreamInVehicleV1,
        DownloadJob, SampClientSdkClientVersion,
    };
    use std::{collections::VecDeque, fs, sync::Arc};

    #[test]
    fn pending_vehicle_removal_queue_is_bounded_and_deduplicated() {
        let mut queue = VecDeque::new();
        assert!(queue_vehicle_removal(&mut queue, 17));
        assert!(queue_vehicle_removal(&mut queue, 17));
        assert_eq!(queue.len(), 1);
        assert!(!queue_vehicle_removal(&mut queue, MAX_SAMP_VEHICLE_POOL_SIZE));
        assert_eq!(queue.front(), Some(&17));

        for vehicle_id in 0..MAX_SAMP_VEHICLE_POOL_SIZE {
            let _ = queue_vehicle_removal(&mut queue, vehicle_id);
        }
        assert_eq!(queue.len(), usize::from(MAX_SAMP_VEHICLE_POOL_SIZE));
        let full_len = queue.len();
        // Re-enqueuing an existing ID succeeds without adding a duplicate.
        assert!(queue_vehicle_removal(&mut queue, MAX_SAMP_VEHICLE_POOL_SIZE - 1));
        assert_eq!(queue.len(), full_len);
        // A new out-of-range ID is rejected once the queue is full.
    }

    #[test]
    fn only_server_to_client_vehicle_rpcs_are_classified() {
        for rpc_id in [220, 222, 225, 227] {
            assert!(is_custom_vehicle_rpc(rpc_id), "server extension RPC {rpc_id} was not classified");
        }

        for rpc_id in [179, 181, 182, 183, 184, 185, 186, 187, 188, 189, 219, 221, 223, 224, 226, 228, 255] {
            assert!(
                !is_custom_vehicle_rpc(rpc_id),
                "native or unrelated RPC {rpc_id} was classified as a vehicle extension"
            );
        }
    }

    #[test]
    fn stream_in_vehicle_export_layout_matches_the_shared_c_abi() {
        assert_eq!(std::mem::size_of::<CustomVehicleStreamInVehicleV1>(), 76);
        assert_eq!(std::mem::offset_of!(CustomVehicleStreamInVehicleV1, vehicle_id), 0);
        assert_eq!(std::mem::offset_of!(CustomVehicleStreamInVehicleV1, custom_model_id), 4);
        assert_eq!(std::mem::offset_of!(CustomVehicleStreamInVehicleV1, position), 12);
        assert_eq!(std::mem::offset_of!(CustomVehicleStreamInVehicleV1, health), 32);
        assert_eq!(std::mem::offset_of!(CustomVehicleStreamInVehicleV1, mods), 51);
        assert_eq!(std::mem::offset_of!(CustomVehicleStreamInVehicleV1, body_colour1), 68);
    }

    #[test]
    fn pending_vehicle_queue_c_abi_coalesces_cancels_and_preserves_latest_record() {
        let queue = unsafe { custom_vehicle_pending_vehicle_queue_create() };
        assert!(!queue.is_null());

        let mut first = CustomVehicleStreamInVehicleV1 {
            vehicle_id: 42,
            custom_model_id: 30_123,
            base_model_id: 400,
            position: [12.0, 34.0, 56.0],
            angle: 90.0,
            health: 950.0,
            ..CustomVehicleStreamInVehicleV1::default()
        };
        assert_eq!(
            unsafe { custom_vehicle_pending_vehicle_queue_enqueue(queue, &first) },
            1
        );

        // A repeated stream-in for the same pending vehicle replaces its snapshot.
        first.angle = 180.0;
        first.siren = 1;
        first.paintjob = 2;
        assert_eq!(
            unsafe { custom_vehicle_pending_vehicle_queue_enqueue(queue, &first) },
            2
        );
        assert_eq!(unsafe { custom_vehicle_pending_vehicle_queue_size(queue) }, 1);

        let mut copied = CustomVehicleStreamInVehicleV1::default();
        assert_eq!(
            unsafe { custom_vehicle_pending_vehicle_queue_pop(queue, &mut copied) },
            1
        );
        assert_eq!(copied.vehicle_id, 42);
        assert_eq!(copied.custom_model_id, 30_123);
        assert_eq!(copied.base_model_id, 400);
        assert_eq!(copied.angle, 180.0);
        assert_eq!(copied.siren, 1);
        assert_eq!(copied.paintjob, 2);
        assert_eq!(copied.position, [12.0, 34.0, 56.0]);
        assert_eq!(unsafe { custom_vehicle_pending_vehicle_queue_pop(queue, &mut copied) }, 0);
        assert_eq!(unsafe { custom_vehicle_pending_vehicle_queue_size(queue) }, 0);

        // Remove RPC cancellation prevents a not-yet-popped vehicle from leaking into the game thread.
        assert_eq!(
            unsafe { custom_vehicle_pending_vehicle_queue_enqueue(queue, &first) },
            1
        );
        assert_eq!(unsafe { custom_vehicle_pending_vehicle_queue_cancel(queue, 42) }, 1);
        assert_eq!(unsafe { custom_vehicle_pending_vehicle_queue_size(queue) }, 0);
        assert_eq!(unsafe { custom_vehicle_pending_vehicle_queue_cancel(queue, 42) }, 0);

        // A destroyed queue can never retain a pending record.
        unsafe { custom_vehicle_pending_vehicle_queue_clear(queue) };
        assert_eq!(unsafe { custom_vehicle_pending_vehicle_queue_destroy(queue) }, 1);
    }

    #[test]
    fn txd_load_queue_retains_buffers_until_native_processing_finishes() {
        let mut queue = TxdLoadQueueState::default();
        let request = PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_123, 30_124].into(),
            loaded_model_ids: Vec::new(),
        };

        assert!(queue.has_capacity_for(request.bytes.len()));
        queue.enqueue(request);
        assert_eq!(queue.pending_count(), 1);
        assert_eq!(queue.buffered_bytes, 4);

        let mut active = queue.take().expect("queued request should be taken");
        assert_eq!(queue.pending_count(), 1);
        assert!(queue.processing);
        assert_eq!(queue.active_checksum, Some((0x1234, 7)));

        active.model_ids.pop_front();
        queue.finish(
            active,
            true,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_123,
                status: 1,
                txd_pool_slot: 17,
                txd_resource_id: 20_017,
            },
        );
        assert_eq!(queue.pending_count(), 1);
        assert_eq!(queue.buffered_bytes, 4);
        assert!(!queue.processing);

        let finished = queue.take().expect("requeued request should remain available");
        queue.finish(
            finished,
            false,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_124,
                status: 1,
                txd_pool_slot: 18,
                txd_resource_id: 20_018,
            },
        );
        assert_eq!(queue.pending_count(), 0);
        assert_eq!(queue.buffered_bytes, 0);
        assert_eq!(queue.result.unwrap().custom_model_id, 30_124);
    }

    #[test]
    fn txd_load_queue_accepts_replay_while_previous_completion_is_active() {
        let mut queue = TxdLoadQueueState::default();
        queue.enqueue(PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_123].into(),
            loaded_model_ids: Vec::new(),
        });

        let active = queue.take().expect("first TXD request should become active");
        assert!(queue.processing);
        assert_eq!(queue.active_checksum, Some((0x1234, 7)));

        // Completion is being sent, but its buffer remains counted until finish.
        queue.allow_next_transfer();
        assert!(queue.processing);
        assert_eq!(queue.buffered_bytes, 4);
        assert!(!queue.contains_checksum(0x1234, 7));

        queue.enqueue(PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_124].into(),
            loaded_model_ids: Vec::new(),
        });
        assert_eq!(queue.pending_count(), 2);
        assert!(queue.contains_checksum(0x1234, 7));
        assert_eq!(queue.buffered_bytes, 8);

        queue.finish(
            active,
            false,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_123,
                status: 1,
                txd_pool_slot: 17,
                txd_resource_id: 20_017,
            },
        );
        assert_eq!(queue.pending_count(), 1);
        assert_eq!(queue.buffered_bytes, 4);

        let replay = queue.take().expect("late replay must remain queued");
        assert_eq!(replay.model_ids.front(), Some(&30_124));
        queue.finish(
            replay,
            false,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_124,
                status: 1,
                txd_pool_slot: 18,
                txd_resource_id: 20_018,
            },
        );
        assert_eq!(queue.pending_count(), 0);
        assert_eq!(queue.buffered_bytes, 0);
    }

    #[test]
    fn txd_load_queue_deduplicates_only_within_the_same_session() {
        let mut queue = TxdLoadQueueState::default();
        queue.active_checksum = Some((0x1234, 7));
        assert!(queue.contains_checksum(0x1234, 7));
        assert!(!queue.contains_checksum(0x1234, 8));

        queue.requests.push_back(PendingTxdLoadRequest {
            checksum: 0x5678,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_123].into(),
            loaded_model_ids: Vec::new(),
        });
        assert!(queue.contains_checksum(0x5678, 7));
        assert!(!queue.contains_checksum(0x5678, 8));
    }

    #[test]
    fn txd_load_queue_session_reset_schedules_loaded_models_for_cleanup() {
        let mut queue = TxdLoadQueueState::default();
        queue.record_loaded_models(&[30_123, 30_124, 30_123]);
        queue.enqueue(PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_126].into(),
            loaded_model_ids: vec![30_125],
        });

        queue.clear_waiting();
        assert!(queue.requests.is_empty());
        assert!(queue.loaded_models.is_empty());
        assert_eq!(queue.cleanup_requests.len(), 3);
        // A partially loaded request is queued first because its TXDs were
        // not yet published as fully completed when the session reset arrived.
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_125,
                native_teardown_complete: false,
            })
        );
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_123,
                native_teardown_complete: false,
            })
        );
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_124,
                native_teardown_complete: false,
            })
        );
        assert!(!queue.has_pending_work());
    }

    #[test]
    fn txd_load_queue_enforces_aggregate_buffer_budget() {
        let mut queue = TxdLoadQueueState::default();
        queue.buffered_bytes = MAX_PENDING_TXD_LOAD_BYTES;
        assert!(!queue.has_capacity_for(1));
        assert!(queue.has_capacity_for(0));
    }

    #[test]
    fn dff_load_queue_merges_models_and_releases_shared_buffer_after_all_attach() {
        let mut queue = DffLoadQueueState::default();
        let bytes = Arc::new(vec![0x10, 0, 0, 0, 4, 0, 0, 0]);
        let request = PendingDffAsset {
            checksum: 0xAABBCCDD,
            expected_size: bytes.len() as u32,
            connection_generation: 12,
            bytes: Arc::clone(&bytes),
            model_ids: vec![30_123],
            attached_model_ids: Vec::new(),
        };

        queue.enqueue(request);
        assert_eq!(queue.buffered_bytes, 8);
        assert!(queue.contains_asset_for_model(
            &CustomVehicleModelRequestV1 {
                new_id: 30_123,
                dff_checksum: 0xAABBCCDD,
                dff_size: 8,
                ..CustomVehicleModelRequestV1::default()
            },
            12
        ));

        queue.enqueue(PendingDffAsset {
            checksum: 0xAABBCCDD,
            expected_size: 8,
            connection_generation: 12,
            bytes: Arc::clone(&bytes),
            model_ids: vec![30_124],
            attached_model_ids: Vec::new(),
        });
        assert_eq!(queue.assets.len(), 1);
        assert_eq!(queue.assets[0].model_ids, vec![30_123, 30_124]);
        assert_eq!(queue.buffered_bytes, 8);

        queue.mark_attached(0xAABBCCDD, 12, 30_123);
        assert_eq!(queue.assets.len(), 1);
        assert!(queue.bytes_for_model(
            &CustomVehicleModelRequestV1 {
                new_id: 30_124,
                dff_checksum: 0xAABBCCDD,
                dff_size: 8,
                ..CustomVehicleModelRequestV1::default()
            },
            12
        ).is_some());

        queue.mark_attached(0xAABBCCDD, 12, 30_124);
        assert!(queue.assets.is_empty());
        assert_eq!(queue.buffered_bytes, 0);
        // A local Arc can outlive queue removal until the native stream call returns.
        assert_eq!(bytes.len(), 8);
    }

    #[test]
    fn txd_session_reset_schedules_completed_and_partially_loaded_models() {
        let mut queue = TxdLoadQueueState::default();
        queue.record_loaded_models(&[30_611, 30_612]);
        queue.enqueue(PendingTxdLoadRequest {
            checksum: 0xA1B2C3D4,
            expected_size: 4,
            connection_generation: 44,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: VecDeque::from([30_612, 30_613]),
            loaded_model_ids: vec![30_612, 30_613],
        });

        queue.clear_waiting_for_lifecycle();

        assert!(queue.requests.is_empty());
        assert!(queue.loaded_models.is_empty());
        assert_eq!(queue.buffered_bytes, 0);
        // Partially loaded transfer owners are cleaned first in request order;
        // the remaining resident model is appended afterwards.
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_612,
                native_teardown_complete: false,
            })
        );
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_613,
                native_teardown_complete: false,
            })
        );
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_611,
                native_teardown_complete: false,
            })
        );
        assert_eq!(queue.take_cleanup(), None);
    }

    #[test]
    fn dff_load_queue_rejects_bytes_from_a_previous_connection_generation() {
        let mut queue = DffLoadQueueState::default();
        queue.enqueue(PendingDffAsset {
            checksum: 0x55667788,
            expected_size: 8,
            connection_generation: 21,
            bytes: Arc::new(vec![0x10, 0, 0, 0, 4, 0, 0, 0]),
            model_ids: vec![30_401],
            attached_model_ids: Vec::new(),
        });
        let model = CustomVehicleModelRequestV1 {
            new_id: 30_401,
            dff_checksum: 0x55667788,
            dff_size: 8,
            ..CustomVehicleModelRequestV1::default()
        };

        assert!(queue.bytes_for_model(&model, 21).is_some());
        assert!(queue.bytes_for_model(&model, 22).is_none());
    }

    #[test]
    fn lifecycle_retires_old_model_before_registering_replacement_generation() {
        let mut lifecycle = VehicleLifecycleState::default();
        let old_generation = CustomVehicleModelRequestV1 {
            model_type: 1,
            base_id: 411,
            new_id: 30_501,
            dff_checksum: 0x1111_2222,
            txd_checksum: 0x3333_4444,
            dff_size: 100,
            txd_size: 40,
            ..CustomVehicleModelRequestV1::default()
        };
        let mut replacement_generation = old_generation;
        replacement_generation.base_id = 415;
        replacement_generation.dff_checksum = 0xAAAA_BBBB;
        replacement_generation.txd_checksum = 0xCCCC_DDDD;

        assert!(lifecycle.register_model(&old_generation));
        lifecycle.mark_failed(30_501);
        assert!(lifecycle.is_failed(30_501));

        lifecycle.begin_retirement();
        assert!(!lifecycle.is_failed(30_501));
        assert!(lifecycle.has_pending_retirement());
        assert_eq!(lifecycle.take_retiring(), Some(30_501));

        lifecycle.requeue_retiring(30_501);
        assert!(lifecycle.has_pending_retirement());
        assert_eq!(lifecycle.take_retiring(), Some(30_501));
        lifecycle.finish_retiring(30_501);
        assert!(!lifecycle.has_pending_retirement());

        // A changed manifest may be registered after the old generation's
        // native TXD/model-info ownership has been completely retired.
        assert!(lifecycle.register_model(&replacement_generation));
        assert!(!lifecycle.is_failed(30_501));
        assert!(!lifecycle.has_pending_retirement());

        // Detect a same-ID replacement even before the C++ controller has
        // allocated a model-info entry for the current manifest generation.
        let mut third_generation = replacement_generation;
        third_generation.dff_checksum = 0xDEAD_BEEF;
        assert!(!lifecycle.register_model(&third_generation));
        assert_eq!(lifecycle.take_retiring(), Some(30_501));
        assert!(!lifecycle.register_model(&third_generation));
        lifecycle.finish_retiring(30_501);
        assert!(lifecycle.register_model(&third_generation));
        assert!(lifecycle.register_model(&third_generation));
        assert!(!lifecycle.has_pending_retirement());
    }

    #[test]
    fn dff_load_queue_failure_drops_only_failed_model_reference() {
        let mut queue = DffLoadQueueState::default();
        queue.enqueue(PendingDffAsset {
            checksum: 0x11223344,
            expected_size: 4,
            connection_generation: 3,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_201, 30_202],
            attached_model_ids: Vec::new(),
        });

        queue.mark_attached(0x11223344, 3, 30_201);
        queue.mark_failed(30_202);

        assert!(queue.failed_for_model(30_202));
        assert!(queue.assets.is_empty());
        assert_eq!(queue.buffered_bytes, 0);
    }

    #[test]
    fn dff_load_queue_reset_releases_buffers_and_failed_model_state() {
        let mut queue = DffLoadQueueState::default();
        queue.enqueue(PendingDffAsset {
            checksum: 0x12345678,
            expected_size: 4,
            connection_generation: 9,
            bytes: Arc::new(vec![4, 3, 2, 1]),
            model_ids: vec![30_301],
            attached_model_ids: Vec::new(),
        });
        queue.mark_failed(30_302);

        queue.clear_waiting();
        assert!(queue.assets.is_empty());
        assert_eq!(queue.buffered_bytes, 0);
        assert!(!queue.failed_for_model(30_302));
    }

    #[test]
    fn txd_load_queue_retains_buffers_until_native_processing_finishes() {
        let mut queue = TxdLoadQueueState::default();
        let request = PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_123, 30_124].into(),
            loaded_model_ids: Vec::new(),
        };

        assert!(queue.has_capacity_for(request.bytes.len()));
        queue.enqueue(request);
        assert_eq!(queue.pending_count(), 1);
        assert_eq!(queue.buffered_bytes, 4);

        let mut active = queue.take().expect("queued request should be taken");
        assert_eq!(queue.pending_count(), 1);
        assert!(queue.processing);
        assert_eq!(queue.active_checksum, Some((0x1234, 7)));

        active.model_ids.pop_front();
        queue.finish(
            active,
            true,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_123,
                status: 1,
                txd_pool_slot: 17,
                txd_resource_id: 20_017,
            },
        );
        assert_eq!(queue.pending_count(), 1);
        assert_eq!(queue.buffered_bytes, 4);
        assert!(!queue.processing);

        let finished = queue.take().expect("requeued request should remain available");
        queue.finish(
            finished,
            false,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_124,
                status: 1,
                txd_pool_slot: 18,
                txd_resource_id: 20_018,
            },
        );
        assert_eq!(queue.pending_count(), 0);
        assert_eq!(queue.buffered_bytes, 0);
        assert_eq!(queue.result.unwrap().custom_model_id, 30_124);
    }

    #[test]
    fn txd_load_queue_accepts_replay_while_previous_completion_is_active() {
        let mut queue = TxdLoadQueueState::default();
        queue.enqueue(PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_123].into(),
            loaded_model_ids: Vec::new(),
        });

        let active = queue.take().expect("first TXD request should become active");
        assert!(queue.processing);
        assert_eq!(queue.active_checksum, Some((0x1234, 7)));

        // Completion is being sent, but its buffer remains counted until finish.
        queue.allow_next_transfer();
        assert!(queue.processing);
        assert_eq!(queue.buffered_bytes, 4);
        assert!(!queue.contains_checksum(0x1234, 7));

        queue.enqueue(PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_124].into(),
            loaded_model_ids: Vec::new(),
        });
        assert_eq!(queue.pending_count(), 2);
        assert!(queue.contains_checksum(0x1234, 7));
        assert_eq!(queue.buffered_bytes, 8);

        queue.finish(
            active,
            false,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_123,
                status: 1,
                txd_pool_slot: 17,
                txd_resource_id: 20_017,
            },
        );
        assert_eq!(queue.pending_count(), 1);
        assert_eq!(queue.buffered_bytes, 4);

        let replay = queue.take().expect("late replay must remain queued");
        assert_eq!(replay.model_ids.front(), Some(&30_124));
        queue.finish(
            replay,
            false,
            TxdLoadOperationResult {
                checksum: 0x1234,
                custom_model_id: 30_124,
                status: 1,
                txd_pool_slot: 18,
                txd_resource_id: 20_018,
            },
        );
        assert_eq!(queue.pending_count(), 0);
        assert_eq!(queue.buffered_bytes, 0);
    }

    #[test]
    fn txd_load_queue_deduplicates_only_within_the_same_session() {
        let mut queue = TxdLoadQueueState::default();
        queue.active_checksum = Some((0x1234, 7));
        assert!(queue.contains_checksum(0x1234, 7));
        assert!(!queue.contains_checksum(0x1234, 8));

        queue.requests.push_back(PendingTxdLoadRequest {
            checksum: 0x5678,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_123].into(),
            loaded_model_ids: Vec::new(),
        });
        assert!(queue.contains_checksum(0x5678, 7));
        assert!(!queue.contains_checksum(0x5678, 8));
    }

    #[test]
    fn txd_load_queue_session_reset_schedules_loaded_models_for_cleanup() {
        let mut queue = TxdLoadQueueState::default();
        queue.record_loaded_models(&[30_123, 30_124, 30_123]);
        queue.enqueue(PendingTxdLoadRequest {
            checksum: 0x1234,
            expected_size: 4,
            connection_generation: 7,
            bytes: Arc::new(vec![1, 2, 3, 4]),
            model_ids: vec![30_126].into(),
            loaded_model_ids: vec![30_125],
        });

        queue.clear_waiting_for_lifecycle();
        assert!(queue.requests.is_empty());
        assert!(queue.loaded_models.is_empty());
        assert_eq!(queue.cleanup_requests.len(), 3);
        // A partially loaded request is queued first because its TXDs were
        // not yet published as fully completed when the session reset arrived.
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_125,
                native_teardown_complete: false,
            })
        );
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_123,
                native_teardown_complete: false,
            })
        );
        assert_eq!(
            queue.take_cleanup(),
            Some(PendingTxdCleanup {
                custom_model_id: 30_124,
                native_teardown_complete: false,
            })
        );
        assert!(!queue.has_pending_work());
    }

    #[test]
    fn txd_load_queue_enforces_aggregate_buffer_budget() {
        let mut queue = TxdLoadQueueState::default();
        queue.buffered_bytes = MAX_PENDING_TXD_LOAD_BYTES;
        assert!(!queue.has_capacity_for(1));
        assert!(queue.has_capacity_for(0));
    }

    #[test]
    fn network_hook_support_covers_all_recognized_sa_mp_profiles() {
        for version in [
            SampClientSdkClientVersion::R1,
            SampClientSdkClientVersion::R2,
            SampClientSdkClientVersion::R3_1,
            SampClientSdkClientVersion::R4_2,
            SampClientSdkClientVersion::R5_1,
            SampClientSdkClientVersion::Dl,
        ] {
            assert!(super::supports_network_version(version));
        }
    }

    #[test]
    fn native_txd_vacancy_callback_accepts_only_exact_success() {
        assert_eq!(normalize_native_txd_slot_vacancy(1), 1);
        assert_eq!(normalize_native_txd_slot_vacancy(0), 0);
        assert_eq!(normalize_native_txd_slot_vacancy(-1), 0);
        assert_eq!(normalize_native_txd_slot_vacancy(-2), 0);
        assert_eq!(normalize_native_txd_slot_vacancy(2), 0);
    }

    #[test]
    fn txd_slot_operation_state_serializes_requests_and_publishes_results() {
        let mut operations = TxdSlotOperationState::default();
        let allocate = TxdSlotOperationRequest {
            kind: TxdSlotOperationKind::Allocate,
            custom_model_id: 30_123,
        };
        let release = TxdSlotOperationRequest {
            kind: TxdSlotOperationKind::Release,
            custom_model_id: 30_123,
        };

        assert!(!operations.has_pending_work());
        assert!(operations.enqueue(allocate));
        assert!(!operations.enqueue(release)); // One request may be outstanding.
        assert!(operations.has_pending_work());

        assert_eq!(operations.take(), Some(allocate));
        assert!(operations.has_pending_work()); // Processing also blocks new work.
        assert_eq!(operations.take(), None);
        assert!(!operations.enqueue(release));

        let completed = TxdSlotOperationResult {
            kind: TxdSlotOperationKind::Allocate,
            custom_model_id: 30_123,
            status: 1,
            txd_pool_slot: 17,
            txd_resource_id: 20_017,
        };
        operations.complete(completed);
        assert!(!operations.has_pending_work());
        assert_eq!(operations.result, Some(completed));

        // A new request invalidates the previous result before it is processed.
        assert!(operations.enqueue(release));
        assert_eq!(operations.result, None);
        assert_eq!(operations.take(), Some(release));
        operations.complete(TxdSlotOperationResult {
            kind: TxdSlotOperationKind::Release,
            custom_model_id: 30_123,
            status: 1,
            txd_pool_slot: 17,
            txd_resource_id: 20_017,
        });
        assert!(!operations.has_pending_work());
    }

    #[test]
    fn txd_pool_probe_rejects_slots_outside_the_native_pool() {
        assert!(is_valid_txd_pool_slot(0));
        assert!(is_valid_txd_pool_slot(4999));
        assert!(!is_valid_txd_pool_slot(-1));
        assert!(!is_valid_txd_pool_slot(5000));
    }

    #[test]
    fn native_vehicle_probe_requires_the_expected_stock_base_model() {
        assert!(is_expected_base_vehicle_model(400, 400));
        assert!(is_expected_base_vehicle_model(611, 611));
        assert!(!is_expected_base_vehicle_model(401, 400));
        assert!(!is_expected_base_vehicle_model(612, 612));
        assert!(!is_expected_base_vehicle_model(30001, 400));
    }

    #[test]
    fn only_profiles_with_verified_native_state_layouts_use_state_14_gate() {
        for version in [
            SampClientSdkClientVersion::R1,
            SampClientSdkClientVersion::R3_1,
            SampClientSdkClientVersion::R5_1,
            SampClientSdkClientVersion::Dl,
        ] {
            assert!(super::has_native_game_state(version));
        }
        for version in [
            SampClientSdkClientVersion::R2,
            SampClientSdkClientVersion::R4_2,
        ] {
            assert!(!super::has_native_game_state(version));
        }
    }

    #[test]
    fn sa_mp_connection_failure_and_disconnect_packets_are_recognized() {
        for packet_id in [29, 31, 32, 33, 36, 37] {
            assert!(is_connection_termination_packet(packet_id));
        }
        for packet_id in [16, 17, 34, 42, 43, 44, 207, 220] {
            assert!(!is_connection_termination_packet(packet_id));
        }
    }

    #[test]
    fn cache_crc32_matches_standard_vector() {
        assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
    }

    #[test]
    fn cache_round_trip_and_tamper_detection() {
        use std::time::{SystemTime, UNIX_EPOCH};

        let unique = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .expect("system clock must be after Unix epoch")
            .as_nanos();
        let root = std::env::temp_dir().join(format!("openmp-custom-vehicle-{unique}"));
        let bytes = b"custom vehicle cache test";
        let job = DownloadJob {
            asset_type: 1,
            checksum: crc32(bytes),
            expected_size: bytes.len() as u32,
            connection_generation: 0,
            url: "https://example.test/model.dff".to_owned(),
        };

        store_verified_cache(&root, &job, bytes).expect("verified cache write should succeed");
        assert_eq!(read_verified_cache(&root, &job).as_deref(), Some(bytes.as_slice()));

        let path = cache_path(&root, &job);
        fs::write(&path, b"modified cache entry").expect("test should modify the cache file");
        assert!(read_verified_cache(&root, &job).is_none());

        fs::remove_dir_all(&root).expect("test cache directory should be removable");
    }
}
