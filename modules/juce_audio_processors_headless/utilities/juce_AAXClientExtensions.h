/*
  ==============================================================================

   This file is part of the JUCE framework.
   Copyright (c) Raw Material Software Limited

   JUCE is an open source framework subject to commercial or open source
   licensing.

   By downloading, installing, or using the JUCE framework, or combining the
   JUCE framework with any other source code, object code, content or any other
   copyrightable work, you agree to the terms of the JUCE End User Licence
   Agreement, and all incorporated terms including the JUCE Privacy Policy and
   the JUCE Website Terms of Service, as applicable, which will bind you. If you
   do not agree to the terms of these agreements, we will not license the JUCE
   framework to you, and you must discontinue the installation or download
   process and cease use of the JUCE framework.

   JUCE End User Licence Agreement: https://juce.com/legal/juce-8-licence/
   JUCE Privacy Policy: https://juce.com/juce-privacy-policy
   JUCE Website Terms of Service: https://juce.com/juce-website-terms-of-service/

   Or:

   You may also use this code under the terms of the AGPLv3:
   https://www.gnu.org/licenses/agpl-3.0.en.html

   THE JUCE FRAMEWORK IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL
   WARRANTIES, WHETHER EXPRESSED OR IMPLIED, INCLUDING WARRANTY OF
   MERCHANTABILITY OR FITNESS FOR A PARTICULAR PURPOSE, ARE DISCLAIMED.

  ==============================================================================
*/

class AAX_IComponentDescriptor;
class AAX_IController;
class AAX_IPropertyMap;
class AAX_IPrivateDataAccess;

namespace juce
{

/**
    Adds an Avid HDX DSP (TI) algorithm beside JUCE's native AAX one, so Pro Tools can run the
    plug-in on DSP as well as natively.

    JUCE's AAX wrapper uses one only when the plug-in sets JucePlugin_AAXDSPExtension=1, and
    otherwise compiles without any of this. When it's set and
    AAXClientExtensions::getAAXDSPExtension() returns an extension:
    - For each main bus layout, JUCE describes its own algorithm, then calls describeComponent(),
      which adds the plug-in's context fields after JUCE's and a TI ProcessProc. All ProcessProcs of
      a component share its context, so the DSP algorithm gets JUCE's fields too, and JUCE's native
      one gets the plug-in's.
    - The data model forwards ResetFieldData() for the plug-in's fields here, and calls
      postPackets() from GenerateCoefficients() and from its periodic TimerWakeup().
    - JUCE registers a Direct Data object whose timer (about every 30 ms) calls timerWakeup(), with
      access to the algorithm's private data, natively and on DSP alike.

    An algorithm on DSP runs apart from the data model, on another chip, so the AudioProcessor's
    processBlock() never runs in its callback. timerWakeup() can run it instead, through its
    ProcessBlock argument, on audio the DSP algorithm hands over in its private data.

    @see AAXClientExtensions::getAAXDSPExtension

    @tags{Audio}
*/
struct JUCE_API AAXDSPExtension
{
    /** The fields of JUCE's algorithm context, by field index: a DSP algorithm's context structure
        starts with them, as pointers, in this order. Fields JUCE doesn't use in a configuration (the
        MIDI nodes of a plug-in without MIDI, say) hold placeholders. The plug-in's own fields
        follow, from firstPluginField.
    */
    enum JUCEField : int32
    {
        inputChannels,    // float**
        outputChannels,   // float**
        bufferSize,       // int32*
        bypass,           // int32*, a data-in port: non-zero while the host bypasses the plug-in
        midiNodeIn,       // AAX_IMIDINode*
        midiNodeOut,      // AAX_IMIDINode*
        pluginInstance,   // private data, host-side only
        preparedFlag,     // private data, host-side only
        meterTapBuffers,  // float* const*
        sideChainBuffers, // int32*
        firstPluginField
    };

    /** Runs the AudioProcessor's processBlock() on a buffer, as JUCE's native algorithm would: under
        its callback lock, in slices no longer than it was prepared for, and bypassed while the host
        bypasses the plug-in. The buffer carries no MIDI.
    */
    struct JUCE_API ProcessBlock
    {
        virtual ~ProcessBlock() = default;

        /** Returns false, leaving the buffer as it was, when the processor isn't prepared or is
            suspended. */
        virtual bool process (AudioBuffer<float>& buffer) = 0;
    };

    virtual ~AAXDSPExtension() = default;

    /** Adds the plug-in's context fields, from firstPluginField on, and its TI ProcessProc, to the
        component JUCE describes for one main bus layout.

        properties holds JUCE's properties of the component, its native plug-in id among them: add
        the TI ones (AAX_eProperty_PlugInID_TI, cycle counts) and pass it to AddProcessProc_TI().
    */
    virtual void describeComponent (AAX_IComponentDescriptor& component,
                                    AAX_IPropertyMap& properties,
                                    const AudioChannelSet& mainInputLayout,
                                    const AudioChannelSet& mainOutputLayout) const = 0;

    /** Initialises one of the plug-in's private-data fields, as AAX_IEffectParameters::ResetFieldData(). */
    virtual void resetFieldData (int32 fieldIndex, void* data, uint32 dataSize) const = 0;

    /** Posts the algorithm's packets, with AAX_IController::PostPacket(). Called on the host's
        non-real-time threads.

        postAll is true from GenerateCoefficients(), where every port's packet should be posted, and
        false from the periodic TimerWakeup() (about every 30 ms), where posting what changed is
        enough.

        @note HDX drops packets posted outside GenerateCoefficients() to ports 16 and 24
              (PT-206161), so give any port posted when postAll is false another field index.
    */
    virtual void postPackets (AAX_IController&, bool postAll) = 0;

    /** Called from the Direct Data timer, about every 30 ms, on a host thread of its own.

        privateData reads and writes the algorithm's private data, wherever the algorithm runs, and
        is valid during this call only. processBlock stays valid, and may be called from any thread,
        until releaseProcessBlock().
    */
    virtual void timerWakeup (AAX_IPrivateDataAccess& privateData, ProcessBlock& processBlock) = 0;

    /** Called first as the host uninitialises the plug-in instance, and again as its AAX wrapper is
        destroyed: stop every use of the ProcessBlock timerWakeup() was given before returning, and
        don't use it again after.
    */
    virtual void releaseProcessBlock() {}
};

//==============================================================================
/**
    An interface to allow an AudioProcessor to implement extended AAX-specific functionality.

    To use this class, create an object that inherits from it, implement the methods, then return
    a pointer to the object in your AudioProcessor `getAAXClientExtensions()` method.

    @see AudioProcessor, VST2ClientExtensions, VST3ClientExtensions

    @tags{Audio}
*/
struct JUCE_API AAXClientExtensions
{
    virtual ~AAXClientExtensions() = default;

    /** AAX plug-ins need to report a unique "plug-in id" for every audio layout
        configuration that your AudioProcessor supports on the main bus. Override this
        function if you want your AudioProcessor to use a custom "plug-in id" (for example
        to stay backward compatible with older versions of JUCE).

        The default implementation will compute a unique integer from the input and output
        layout and add this value to the 4 character code 'jcaa' (for native AAX) or 'jyaa'
        (for AudioSuite plug-ins).
    */
    virtual int32 getPluginIDForMainBusConfig (const AudioChannelSet& mainInputLayout,
                                               const AudioChannelSet& mainOutputLayout,
                                               bool idForAudioSuite) const;

    /** Returns an optional filename (including extension) for a page file to be used.

        A page file allows an AAX plugin to specify how its parameters are displayed on
        various control surfaces. For more information read the Page Table Guide in the
        AAX SDK documentation.

        By default this file will be searched for in `*.aaxplugin/Contents/Resources`.

        @see getPageFileSearchPath
    */
    virtual String getPageFileName() const;

    /** Optionally returns a search path for finding a page table file.

        This can be useful for specifying a location outside the plugin bundle so users can
        make changes to a page table file without breaking any code signatures.

        If this function returns a default-constructed File, then a default location will be used.
        The AAX SDK states this location will be `*.aaxplugin/Contents/Resources`.

        @note The returned path should be an absolute path to a directory.

        @see getPageFileName
    */
    virtual File getPageFileSearchPath() const { return {}; }

    /** Returns an extension that adds an HDX DSP algorithm beside JUCE's native one, or nullptr
        (the default). It's queried on the temporary instance JUCE describes the plug-in with, and
        on each instance's data model, and only when the plug-in sets JucePlugin_AAXDSPExtension=1.

        @see AAXDSPExtension
    */
    virtual AAXDSPExtension* getAAXDSPExtension() const { return nullptr; }
};

} // namespace juce
