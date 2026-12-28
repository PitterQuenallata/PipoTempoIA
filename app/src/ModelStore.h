// El modelo de letra: no va en el paquete. Solo se descarga cuando la persona lo pide, en la carpeta de
// datos comun a todas las instancias, y no se usa hasta comprobar su SHA256.
#pragma once
#include <juce_core/juce_core.h>

#include <atomic>
#include <functional>
#include <mutex>

#include "pipo/Common.h"

namespace pipoapp {

struct ModelSpec {
    juce::String url, fileName, sha256;
    juce::int64 size = 0;
    static ModelSpec lyrics(); // whisper large-v3-turbo-q5_0, revision y hash fijos
};

// Mensajes ya escritos para la persona.
struct ModelStoreError : pipo::Error {
    explicit ModelStoreError(const juce::String& message) : pipo::Error(message.toStdString()) {}
};

// Permite cortar desde otro hilo una descarga que esta esperando a la red.
class Connection {
public:
    void cancel();

private:
    friend class ModelStore;
    std::mutex mutex_;
    juce::WebInputStream* stream_ = nullptr;
    bool cancelled_ = false;
};

class ModelStore {
public:
    using FreeSpace = std::function<juce::int64(const juce::File&)>;
    ModelStore(juce::File folder, ModelSpec spec, FreeSpace freeSpace = {});

    juce::File file() const { return folder_.getChildFile(spec_.fileName); }
    juce::File partFile() const { return folder_.getChildFile(spec_.fileName + ".part"); }
    bool ready() const { return file().getSize() == spec_.size; } // solo se renombra tras comprobarlo
    juce::int64 partialBytes() const { return partFile().getSize(); }
    const ModelSpec& spec() const { return spec_; }

    // Lanzan pipo::Cancelled o ModelStoreError. `restart`: tirar lo descargado a medias.
    void download(bool restart, const pipo::Job& job, Connection& connection) const;
    void install(const juce::File& source, const pipo::Job& job) const; // archivo ya descargado
    bool remove() const;

private:
    void verifyAndRename(const juce::File& candidate, const pipo::Job& job) const;
    void needSpace(juce::int64 bytes) const;

    juce::File folder_;
    ModelSpec spec_;
    FreeSpace freeSpace_;
};

} // namespace pipoapp
