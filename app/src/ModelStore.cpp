#include "ModelStore.h"

#include <juce_cryptography/juce_cryptography.h>

#include <filesystem>

#include "Files.h"
#include "Text.h"

namespace pipoapp {
namespace {

// Para que calcular el hash de 550 MB se pueda cancelar.
class CancellableInput : public juce::InputStream {
public:
    CancellableInput(const juce::File& file, const pipo::Job& job) : in_(file), job_(job), total_(file.getSize()) {}
    bool openedOk() const { return in_.openedOk(); }
    juce::int64 getTotalLength() override { return total_; }
    bool isExhausted() override { return stopped() || in_.isExhausted(); }
    juce::int64 getPosition() override { return in_.getPosition(); }
    bool setPosition(juce::int64 p) override { return in_.setPosition(p); }
    int read(void* destination, int bytes) override {
        if (stopped()) return 0;
        const int n = in_.read(destination, bytes);
        if (job_.progress && total_ > 0 && (++calls_ % 4096) == 0)
            job_.progress(static_cast<double>(in_.getPosition()) / static_cast<double>(total_));
        return n;
    }

private:
    bool stopped() const { return job_.cancel && job_.cancel->load(); }
    juce::FileInputStream in_;
    const pipo::Job& job_;
    juce::int64 total_;
    int calls_ = 0;
};

juce::String megabytes(juce::int64 bytes) { return juce::String((bytes + 500000) / 1000000) + " MB"; }

} // namespace

ModelSpec ModelSpec::lyrics() {
    return {"https://huggingface.co/ggerganov/whisper.cpp/resolve/5359861c739e955e79d9a303bcbc70fb988958b1/"
            "ggml-large-v3-turbo-q5_0.bin",
            "ggml-large-v3-turbo-q5_0.bin", "394221709cd5ad1f40c46e6031ca61bce88931e6e088c188294c6d5a55ffa7e2",
            574041195};
}

void Connection::cancel() {
    const std::lock_guard lock(mutex_);
    cancelled_ = true;
    if (stream_ != nullptr) stream_->cancel();
}

ModelStore::ModelStore(juce::File folder, ModelSpec spec, FreeSpace freeSpace)
    : folder_(std::move(folder)), spec_(std::move(spec)), freeSpace_(std::move(freeSpace)) {
    if (!freeSpace_) freeSpace_ = [](const juce::File& f) { return f.getBytesFreeOnVolume(); };
}

void ModelStore::needSpace(juce::int64 bytes) const {
    constexpr juce::int64 kMargin = 200 * 1000 * 1000; // no llenar el disco del todo
    const auto free = freeSpace_(folder_);
    if (free < bytes + kMargin)
        throw ModelStoreError(tx("No hay espacio suficiente en el disco: hacen falta ") + megabytes(bytes + kMargin) +
                              " libres y quedan " + megabytes(juce::jmax<juce::int64>(0, free)) + ".");
}

void ModelStore::verifyAndRename(const juce::File& candidate, const pipo::Job& job) const {
    CancellableInput in(candidate, job);
    if (!in.openedOk()) throw ModelStoreError(tx("No se puede leer el archivo: ") + candidate.getFileName());
    const auto hash = juce::SHA256(in).toHexString();
    job.check();
    if (candidate.getSize() != spec_.size || !hash.equalsIgnoreCase(spec_.sha256)) {
        candidate.deleteFile();
        throw ModelStoreError(tx("El archivo no es el esperado (la comprobación SHA256 no coincide) y se ha descartado. "
                                 "Vuelve a intentarlo."));
    }
    // Renombrar es atomico: nadie ve nunca un modelo a medias.
    std::error_code error;
    std::filesystem::rename(toPath(candidate), toPath(file()), error);
    if (error) throw ModelStoreError(tx("No se puede guardar el modelo en la carpeta de datos."));
}

void ModelStore::download(bool restart, const pipo::Job& job, Connection& connection) const {
    {
        const std::lock_guard lock(connection.mutex_);
        connection.cancelled_ = false;
    }
    if (ready()) return;
    if (!ensureFolder(folder_)) throw ModelStoreError(tx("No se puede escribir en la carpeta de datos de la aplicación."));
    const auto part = partFile();
    if (restart || part.getSize() > spec_.size) part.deleteFile();
    auto have = part.getSize();
    if (have < spec_.size) {
        needSpace(spec_.size - have);
        job.report(static_cast<double>(have) / static_cast<double>(spec_.size));
        juce::WebInputStream stream(juce::URL(spec_.url), false);
        stream.withConnectionTimeout(30000).withNumRedirectsToFollow(8);
        if (have > 0) stream.withExtraHeaders("Range: bytes=" + juce::String(have) + "-");
        struct Registration {
            Connection& c;
            Registration(Connection& connection_, juce::WebInputStream& s) : c(connection_) {
                const std::lock_guard lock(c.mutex_);
                if (c.cancelled_) throw pipo::Cancelled();
                c.stream_ = &s;
            }
            ~Registration() {
                const std::lock_guard lock(c.mutex_);
                c.stream_ = nullptr;
            }
        } registration(connection, stream);
        job.check();
        const bool connected = stream.connect(nullptr);
        job.check();
        const int status = stream.getStatusCode();
        const auto offline = tx("No se puede conectar para descargar. Comprueba la conexión a internet e inténtalo de nuevo.");
        if (!connected || status == 0) throw ModelStoreError(offline);
        if (status == 416) part.deleteFile(); // lo guardado no encaja: empezar de nuevo la proxima vez
        if (status != 200 && status != 206)
            throw ModelStoreError(tx("El servidor no permitió la descarga (código ") + juce::String(status) +
                                  tx("). Inténtalo más tarde."));
        if (status == 200 && have > 0) { // el servidor no sabe continuar
            part.deleteFile();
            have = 0;
            needSpace(spec_.size);
        }
        {
            juce::FileOutputStream out(part);
            if (!out.openedOk()) throw ModelStoreError(tx("No se puede escribir en la carpeta de datos de la aplicación."));
            juce::HeapBlock<char> buffer(1 << 18);
            while (have < spec_.size) {
                job.check();
                const int n = stream.read(buffer.getData(), 1 << 18);
                job.check();
                if (n <= 0) break;
                if (have + n > spec_.size) {
                    part.deleteFile();
                    throw ModelStoreError(tx("El servidor envió un archivo distinto del esperado. Vuelve a intentarlo."));
                }
                if (!out.write(buffer.getData(), static_cast<std::size_t>(n)))
                    throw ModelStoreError(tx("Falló la escritura de la descarga. Revisa el espacio libre en el disco."));
                have += n;
                job.report(static_cast<double>(have) / static_cast<double>(spec_.size));
            }
            out.flush();
            if (out.getStatus().failed())
                throw ModelStoreError(tx("Falló la escritura de la descarga. Revisa el espacio libre en el disco."));
        }
        if (have < spec_.size)
            throw ModelStoreError(tx("La descarga se interrumpió. Lo descargado se conserva: pulsa «Continuar descarga»."));
    }
    verifyAndRename(part, job);
}

void ModelStore::install(const juce::File& source, const pipo::Job& job) const {
    if (source.getSize() != spec_.size)
        throw ModelStoreError(tx("Ese archivo no es el modelo que hace falta: ") + spec_.fileName + " (" + megabytes(spec_.size) + ").");
    if (!ensureFolder(folder_)) throw ModelStoreError(tx("No se puede escribir en la carpeta de datos de la aplicación."));
    needSpace(spec_.size);
    // Se comprueba la copia, no el original: asi lo que se usa es lo comprobado.
    const auto copy = folder_.getChildFile(spec_.fileName + ".copia");
    copy.deleteFile();
    job.check();
    if (!source.copyFileTo(copy)) {
        copy.deleteFile();
        throw ModelStoreError(tx("No se puede copiar el archivo. Revisa el espacio libre."));
    }
    try {
        verifyAndRename(copy, job);
    } catch (...) {
        copy.deleteFile();
        throw;
    }
    partFile().deleteFile();
}

bool ModelStore::remove() const {
    partFile().deleteFile();
    return !file().exists() || file().deleteFile();
}

} // namespace pipoapp
