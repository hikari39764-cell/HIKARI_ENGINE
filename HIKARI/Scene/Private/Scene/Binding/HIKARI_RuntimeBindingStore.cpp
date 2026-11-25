#include "Scene/Binding/HIKARI_RuntimeBindingStore.h"

#include <algorithm>
#include <utility>

#include "Core/Numeric/HIKARI_NonZeroCounter.h"

namespace HIKARI::BINDING {
namespace {
std::atomic<uint64_t> gNextStoreInstanceId{1u};
thread_local std::shared_ptr<const Snapshot> gCurrentSnapshot{};

bool IsWritableValue(const VariableDefinition& definition, const Value& value) noexcept {
    return IsValueCompatible(value, definition.defaultValue.type) && IsValueFinite(value) &&
           (!definition.hasRange || IsValueWithinRange(value, definition.minimum, definition.maximum));
}
} // namespace

RuntimeBindingStore::RuntimeBindingStore() noexcept : instanceId_(NUMERIC::AllocateNonZero(gNextStoreInstanceId)) {}

const Value* Snapshot::Find(std::string_view id) const noexcept {
    const auto found = values.find(std::string(id));
    return found == values.end() ? nullptr : &found->second;
}

bool RuntimeBindingStore::Initialize(Catalog catalog) {
    Clear();
    return ReplaceCatalog(std::move(catalog), false);
}

bool RuntimeBindingStore::ReloadCatalog(Catalog catalog) { return ReplaceCatalog(std::move(catalog), true); }

void RuntimeBindingStore::Clear() {
    catalog_ = {};
    values_.clear();
    writers_.clear();
    objectValues_.clear();
    events_.clear();
    publishedSnapshot_.store({}, std::memory_order_release);
    revision_ = 0u;
    eventSequence_ = 0u;
    frameIndex_ = 0u;
    eventAdmissionStats_ = {};
    snapshotDirty_ = true;
}

const Catalog& RuntimeBindingStore::GetCatalog() const noexcept { return catalog_; }

uint64_t RuntimeBindingStore::GetInstanceId() const noexcept { return instanceId_; }

uint64_t RuntimeBindingStore::GetRevision() const noexcept { return revision_; }

bool RuntimeBindingStore::ReadVariable(std::string_view variableId, Value& outValue) const noexcept {
    const auto found = values_.find(std::string(variableId));
    if (found == values_.end()) {
        return false;
    }
    outValue = found->second;
    return true;
}

bool RuntimeBindingStore::WriteVariable(std::string_view variableId, const Value& value, std::string_view writerId) {
    if (writerId.empty()) {
        return false;
    }
    const VariableDefinition* definition = catalog_.FindVariable(variableId);
    if (definition == nullptr || !IsWritableValue(*definition, value)) {
        return false;
    }

    const std::string id(variableId);
    auto owner = writers_.find(id);
    if (owner == writers_.end()) {
        writers_.emplace(id, writerId);
    } else if (owner->second != writerId) {
        return false;
    }
    auto current = values_.find(id);
    if (current == values_.end() || current->second != value) {
        values_[id] = value;
        ++revision_;
        snapshotDirty_ = true;
    }
    return true;
}

RuntimeBindingStore::GameParamWrite RuntimeBindingStore::WriteGameParam(std::string_view variableId, const Value& value,
                                                                        std::string_view writerId) {
    if (variableId.empty() || writerId.empty() || !IsValueFinite(value)) {
        return GameParamWrite::Invalid;
    }
    const VariableDefinition* definition = catalog_.FindVariable(variableId);
    const bool typeConflict = definition != nullptr && !IsValueCompatible(value, definition->defaultValue.type);
    const std::string id(variableId);
    const auto owner = writers_.find(id);
    if (owner == writers_.end()) {
        writers_.emplace(id, writerId);
    } else if (owner->second != writerId) {
        return GameParamWrite::WriterConflict;
    }
    auto current = values_.find(id);
    if (current == values_.end() || current->second != value) {
        values_[id] = value;
        ++revision_;
        snapshotDirty_ = true;
    }
    return typeConflict ? GameParamWrite::TypeConflict : GameParamWrite::Written;
}

void RuntimeBindingStore::ClearGameParams(std::string_view writerId) noexcept {
    try {
        for (auto writer = writers_.begin(); writer != writers_.end();) {
            if (writer->second != writerId) {
                ++writer;
                continue;
            }
            const VariableDefinition* definition = catalog_.FindVariable(writer->first);
            if (definition != nullptr) {
                values_[writer->first] = definition->defaultValue;
            } else {
                values_.erase(writer->first);
            }
            writer = writers_.erase(writer);
            ++revision_;
            snapshotDirty_ = true;
        }
    } catch (...) {
    }
}

bool RuntimeBindingStore::ReadObjectVariable(RuntimeObjectHandle object, std::string_view variableId,
                                             Value& outValue) const noexcept {
    if (!object.IsValid()) {
        return false;
    }
    const VariableDefinition* definition = catalog_.FindVariable(variableId);
    if (definition == nullptr) {
        return false;
    }
    const auto objectValues = objectValues_.find(object.ToValue());
    if (objectValues != objectValues_.end()) {
        const auto value = objectValues->second.find(std::string(variableId));
        if (value != objectValues->second.end()) {
            outValue = value->second.value;
            return true;
        }
    }
    outValue = definition->defaultValue;
    return true;
}

bool RuntimeBindingStore::WriteObjectVariable(RuntimeObjectHandle object, std::string_view variableId,
                                              const Value& value, std::string_view writerId) {
    if (!object.IsValid() || variableId.empty() || writerId.empty()) {
        return false;
    }
    const VariableDefinition* definition = catalog_.FindVariable(variableId);
    if (definition == nullptr || !IsWritableValue(*definition, value)) {
        return false;
    }

    auto [objectValues, insertedObject] = objectValues_.try_emplace(object.ToValue());
    auto [scopedValue, insertedValue] =
        objectValues->second.try_emplace(std::string(variableId), ObjectVariableValue{value, std::string(writerId)});
    if (insertedValue) {
        return true;
    }
    if (scopedValue->second.writerId != writerId) {
        if (insertedObject && objectValues->second.empty()) {
            objectValues_.erase(objectValues);
        }
        return false;
    }
    scopedValue->second.value = value;
    return true;
}

bool RuntimeBindingStore::ReleaseObjectVariableWriter(RuntimeObjectHandle object, std::string_view variableId,
                                                      std::string_view writerId) noexcept {
    if (!object.IsValid()) {
        return false;
    }
    const auto objectValues = objectValues_.find(object.ToValue());
    if (objectValues == objectValues_.end()) {
        return false;
    }
    const auto scopedValue = objectValues->second.find(std::string(variableId));
    if (scopedValue == objectValues->second.end() || scopedValue->second.writerId != writerId) {
        return false;
    }
    objectValues->second.erase(scopedValue);
    if (objectValues->second.empty()) {
        objectValues_.erase(objectValues);
    }
    return true;
}

void RuntimeBindingStore::ReleaseObjectVariableWriters(RuntimeObjectHandle object, std::string_view writerId) noexcept {
    if (!object.IsValid()) {
        return;
    }
    const auto objectValues = objectValues_.find(object.ToValue());
    if (objectValues == objectValues_.end()) {
        return;
    }
    std::erase_if(objectValues->second, [writerId](const auto& entry) { return entry.second.writerId == writerId; });
    if (objectValues->second.empty()) {
        objectValues_.erase(objectValues);
    }
}

bool RuntimeBindingStore::ReleaseWriter(std::string_view variableId, std::string_view writerId) noexcept {
    const auto found = writers_.find(std::string(variableId));
    if (found == writers_.end() || found->second != writerId) {
        return false;
    }
    writers_.erase(found);
    return true;
}

bool RuntimeBindingStore::ResetVariableToDefault(std::string_view variableId, std::string_view writerId) {
    const VariableDefinition* definition = catalog_.FindVariable(variableId);
    if (definition == nullptr) {
        return false;
    }
    const std::string id(variableId);
    const auto writer = writers_.find(id);
    if (writer == writers_.end() || writer->second != writerId) {
        return false;
    }
    const auto current = values_.find(id);
    if (current == values_.end() || current->second != definition->defaultValue) {
        values_[id] = definition->defaultValue;
        ++revision_;
        snapshotDirty_ = true;
    }
    writers_.erase(writer);
    return true;
}

std::string_view RuntimeBindingStore::GetWriter(std::string_view variableId) const noexcept {
    const auto found = writers_.find(std::string(variableId));
    return found == writers_.end() ? std::string_view{} : std::string_view(found->second);
}

void RuntimeBindingStore::BeginFrame(uint64_t frameIndex) {
    if (frameIndex_ != frameIndex) {
        eventAdmissionStats_.acceptedThisFrame = 0u;
        eventAdmissionStats_.budgetRejectionsThisFrame = 0u;
    }
    frameIndex_ = frameIndex;
    const uint64_t oldestRetainedFrame = frameIndex_ > 0u ? frameIndex_ - 1u : 0u;
    std::erase_if(events_,
                  [oldestRetainedFrame](const EventRecord& event) { return event.frameIndex < oldestRetainedFrame; });
}

bool RuntimeBindingStore::Emit(std::string_view eventId, RuntimeObjectHandle sourceObject, const Value* payload) {
    const EventDefinition* definition = catalog_.FindEvent(eventId);
    if (definition == nullptr || definition->hasPayload != (payload != nullptr) ||
        (payload != nullptr && !IsValueCompatible(*payload, definition->payloadType)) ||
        (payload != nullptr && !IsValueFinite(*payload))) {
        return false;
    }
    if (eventAdmissionStats_.acceptedThisFrame >= kMaximumRuntimeBindingEventsPerFrame) {
        ++eventAdmissionStats_.budgetRejectionsThisFrame;
        ++eventAdmissionStats_.budgetRejectionsTotal;
        return false;
    }
    EventRecord record{};
    record.sequence = ++eventSequence_;
    record.frameIndex = frameIndex_;
    record.eventId = eventId;
    record.sourceObject = sourceObject;
    record.hasPayload = payload != nullptr;
    if (payload != nullptr) {
        record.payload = *payload;
    }
    events_.push_back(std::move(record));
    ++eventAdmissionStats_.acceptedThisFrame;
    return true;
}

const std::vector<EventRecord>& RuntimeBindingStore::GetEvents() const noexcept { return events_; }

const RuntimeBindingEventAdmissionStats& RuntimeBindingStore::GetEventAdmissionStats() const noexcept {
    return eventAdmissionStats_;
}

std::vector<const EventRecord*> RuntimeBindingStore::FindEvents(std::string_view eventId) const {
    return FindEventsAfter(eventId, 0u);
}

std::vector<const EventRecord*> RuntimeBindingStore::FindEventsAfter(std::string_view eventId,
                                                                     uint64_t sequence) const {
    std::vector<const EventRecord*> result{};
    for (const EventRecord& event : events_) {
        if (event.sequence > sequence && event.eventId == eventId) {
            result.push_back(&event);
        }
    }
    return result;
}

std::shared_ptr<const Snapshot> RuntimeBindingStore::PublishSnapshot() {
    std::shared_ptr<const Snapshot> current = publishedSnapshot_.load(std::memory_order_acquire);
    if (!snapshotDirty_ && current != nullptr) {
        return current;
    }
    auto snapshot = std::make_shared<Snapshot>();
    snapshot->storeInstanceId = instanceId_;
    snapshot->revision = revision_;
    snapshot->values = values_;
    publishedSnapshot_.store(snapshot, std::memory_order_release);
    snapshotDirty_ = false;
    return snapshot;
}

std::shared_ptr<const Snapshot> RuntimeBindingStore::GetPublishedSnapshot() const noexcept {
    return publishedSnapshot_.load(std::memory_order_acquire);
}

bool RuntimeBindingStore::ReplaceCatalog(Catalog catalog, bool preserveValues) {
    const std::vector<CatalogDiagnostic> diagnostics = ValidateCatalog(catalog);
    if (HasCatalogErrors(diagnostics)) {
        return false;
    }

    std::unordered_map<std::string, Value> nextValues{};
    nextValues.reserve(catalog.variables.size());
    for (const VariableDefinition& definition : catalog.variables) {
        const auto existing = values_.find(definition.id);
        const bool hasLiveWriter = writers_.contains(definition.id);
        if (preserveValues && hasLiveWriter && existing != values_.end() &&
            IsValueCompatible(existing->second, definition.defaultValue.type) && IsValueFinite(existing->second) &&
            (!definition.hasRange || IsValueWithinRange(existing->second, definition.minimum, definition.maximum))) {
            nextValues.emplace(definition.id, existing->second);
        } else {
            nextValues.emplace(definition.id, definition.defaultValue);
        }
    }
    std::erase_if(writers_, [this, &catalog](const auto& writer) {
        const VariableDefinition* previous = catalog_.FindVariable(writer.first);
        const VariableDefinition* next = catalog.FindVariable(writer.first);
        return previous == nullptr || next == nullptr || previous->defaultValue.type != next->defaultValue.type;
    });
    if (!preserveValues) {
        objectValues_.clear();
    } else {
        std::erase_if(objectValues_, [this, &catalog](auto& objectValues) {
            std::erase_if(objectValues.second, [this, &catalog](auto& scopedValue) {
                const VariableDefinition* previous = catalog_.FindVariable(scopedValue.first);
                const VariableDefinition* next = catalog.FindVariable(scopedValue.first);
                if (previous == nullptr || next == nullptr || previous->defaultValue.type != next->defaultValue.type) {
                    return true;
                }
                if (!IsWritableValue(*next, scopedValue.second.value)) {
                    scopedValue.second.value = next->defaultValue;
                }
                return false;
            });
            return objectValues.second.empty();
        });
    }
    catalog_ = std::move(catalog);
    values_ = std::move(nextValues);
    events_.clear();
    ++revision_;
    snapshotDirty_ = true;
    (void)PublishSnapshot();
    return true;
}

ScopedSnapshot::ScopedSnapshot(std::shared_ptr<const Snapshot> snapshot) noexcept
    : previous_(std::move(gCurrentSnapshot)) {
    gCurrentSnapshot = std::move(snapshot);
}

ScopedSnapshot::~ScopedSnapshot() { gCurrentSnapshot = std::move(previous_); }

} // namespace HIKARI::BINDING
