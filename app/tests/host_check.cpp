// Carga un plugin ya compilado, le restaura un estado con una cancion y comprueba con que motor analiza
// (el modelo y la biblioteca de ONNX Runtime salen de dentro del paquete). Dos instancias a la vez.
// Uso: pipo_host_check <plugin.vst3 | AudioUnit> <cancion.wav> <ai|dsp>
#include <juce_audio_processors/juce_audio_processors.h>
#if JUCE_MAC
#include <CoreFoundation/CoreFoundation.h>
#endif

#include <cstdio>

// El estado de un AU es una lista de propiedades; el de JUCE va en la clave "jucePluginState".
#if JUCE_MAC
CFMutableDictionaryRef auState(juce::AudioPluginInstance& plugin) {
    juce::MemoryBlock block;
    plugin.getStateInformation(block);
    const auto data = CFDataCreate(nullptr, static_cast<const UInt8*>(block.getData()), static_cast<CFIndex>(block.getSize()));
    const auto plist = CFPropertyListCreateWithData(nullptr, data, kCFPropertyListMutableContainers, nullptr, nullptr);
    CFRelease(data);
    return static_cast<CFMutableDictionaryRef>(const_cast<void*>(plist));
}

juce::String readAuState(juce::AudioPluginInstance& plugin) {
    juce::String text;
    if (const auto dict = auState(plugin)) {
        if (const auto value = static_cast<CFDataRef>(CFDictionaryGetValue(dict, CFSTR("jucePluginState"))))
            text = juce::String::fromUTF8(reinterpret_cast<const char*>(CFDataGetBytePtr(value)),
                                          static_cast<int>(CFDataGetLength(value)));
        CFRelease(dict);
    }
    return text;
}

void writeAuState(juce::AudioPluginInstance& plugin, const juce::String& state) {
    if (const auto dict = auState(plugin)) {
        const auto value = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(state.toRawUTF8()),
                                        static_cast<CFIndex>(state.getNumBytesAsUTF8()));
        CFDictionarySetValue(dict, CFSTR("jucePluginState"), value);
        CFRelease(value);
        const auto data = CFPropertyListCreateData(nullptr, dict, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
        plugin.setStateInformation(CFDataGetBytePtr(data), static_cast<int>(CFDataGetLength(data)));
        CFRelease(data);
        CFRelease(dict);
    }
}
#else
juce::String readAuState(juce::AudioPluginInstance&) { return {}; }
void writeAuState(juce::AudioPluginInstance&, const juce::String&) {}
#endif

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const juce::ScopedJuceInitialiser_GUI gui;
    juce::AudioPluginFormatManager formats;
    juce::addDefaultFormatsToManager(formats);

    const juce::String target(juce::String::fromUTF8(argv[1]));
    juce::OwnedArray<juce::PluginDescription> found;
    for (auto* format : formats.getFormats()) {
        if (target.endsWith(".vst3") && format->getName() == "VST3") format->findAllTypesForFile(found, target);
        else if (!target.endsWith(".vst3") && format->getName() == "AudioUnit")
            format->findAllTypesForFile(found, target);
    }
    if (found.isEmpty()) {
        std::printf("FALLO: no se encuentra el plugin\n");
        return 1;
    }
    juce::String error;
    std::unique_ptr<juce::AudioPluginInstance> a, b;
    a = formats.createPluginInstance(*found[0], 44100, 512, error);
    b = formats.createPluginInstance(*found[0], 44100, 512, error);
    if (!a || !b) {
        std::printf("FALLO: %s\n", error.toRawUTF8());
        return 1;
    }
    std::printf("cargado: %s (%s), fabricante %s, dos instancias\n", found[0]->name.toRawUTF8(),
                found[0]->pluginFormatName.toRawUTF8(), found[0]->manufacturerName.toRawUTF8());

    // Se parte del estado del propio plugin para conservar el envoltorio de cada formato.
    const juce::String song = juce::String::fromUTF8(argv[2]);
    const auto state = "<pipoTempoIA version=\"1\" song=\"" + song + "\" targetBpm=\"111\"/>";
    const auto engineOf = [&](juce::AudioPluginInstance& plugin) -> juce::String {
        juce::MemoryBlock block;
        plugin.getStateInformation(block);
        juce::String text = block.toString();
        if (found[0]->pluginFormatName == "VST3") {
            if (auto xml = juce::AudioProcessor::getXmlFromBinary(block.getData(), static_cast<int>(block.getSize())))
                if (auto* component = xml->getChildByName("IComponent")) {
                    juce::MemoryBlock inner;
                    inner.fromBase64Encoding(component->getAllSubText());
                    text = juce::String::fromUTF8(static_cast<const char*>(inner.getData()), static_cast<int>(inner.getSize()));
                }
        } else {
            text = readAuState(plugin);
        }
        const auto at = text.indexOf("engine=\"");
        return at < 0 ? juce::String() : text.substring(at + 8).upToFirstOccurrenceOf("\"", false, false);
    };
    const auto restore = [&](juce::AudioPluginInstance& plugin) {
        if (found[0]->pluginFormatName == "VST3") {
            juce::MemoryBlock inner(state.toRawUTF8(), state.getNumBytesAsUTF8());
            juce::XmlElement xml("VST3PluginState");
            xml.createNewChildElement("IComponent")->addTextElement(inner.toBase64Encoding());
            juce::MemoryBlock block;
            juce::AudioProcessor::copyXmlToBinary(xml, block);
            plugin.setStateInformation(block.getData(), static_cast<int>(block.getSize()));
        } else {
            writeAuState(plugin, state);
        }
    };
    restore(*a);
    restore(*b);
    juce::String ea, eb;
    for (int i = 0; i < 600 && (ea.isEmpty() || eb.isEmpty()); ++i) {
        juce::Thread::sleep(100);
        ea = engineOf(*a);
        eb = engineOf(*b);
    }
    // Audio intacto sin vista previa.
    a->prepareToPlay(44100, 512);
    juce::AudioBuffer<float> buffer(juce::jmax(2, a->getTotalNumInputChannels()), 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 512; ++i) buffer.setSample(0, i, 0.25f);
    a->processBlock(buffer, midi);
    const bool intact = buffer.getSample(0, 100) == 0.25f;
    a->releaseResources();
    std::printf("motor: %s / %s; audio intacto: %s\n", ea.toRawUTF8(), eb.toRawUTF8(), intact ? "si" : "no");
    const bool ok = ea == argv[3] && eb == argv[3] && intact;
    std::printf("%s\n", ok ? "OK" : "FALLO");
    return ok ? 0 : 1;
}
