// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "camerasource.h"

#include <QtGlobal>

#include "kitsi_media_debug.h"

namespace {

/** One format a camera offers, reduced to the numbers worth comparing. */
struct Format
{
    int width = 0;
    int height = 0;
    int fpsNumerator = 0;
    int fpsDenominator = 1;
    bool jpeg = false;

    bool isSmooth() const
    {
        return fpsDenominator > 0 && fpsNumerator >= CameraSource::SmoothFramerate * fpsDenominator;
    }

    /**
     * Whether this format is the better one to ask for.
     *
     * A smooth picture wins outright, because the alternative is a webcam grinding
     * out five uncompressed frames a second. Among equals the taller picture wins,
     * and JPEG breaks the remaining ties.
     */
    bool beats(const Format &other) const
    {
        if (height == 0) {
            return false;
        }
        if (other.height == 0) {
            return true;
        }
        if (isSmooth() != other.isSmooth()) {
            return isSmooth();
        }
        if (height != other.height) {
            return height > other.height;
        }
        return jpeg && !other.jpeg;
    }
};

/**
 * The largest value @p field can take without exceeding @p limit.
 *
 * Cameras describe a size either as one number or as a range, and a range is worth
 * taking the top of rather than whatever GStreamer would settle on by default.
 */
bool largestWithin(const GstStructure *structure, const char *field, int limit, int *result)
{
    const GValue *value = gst_structure_get_value(structure, field);
    if (!value) {
        return false;
    }

    if (G_VALUE_HOLDS_INT(value)) {
        const int fixed = g_value_get_int(value);
        if (fixed > limit) {
            return false;
        }
        *result = fixed;
        return true;
    }

    if (GST_VALUE_HOLDS_INT_RANGE(value)) {
        const int low = gst_value_get_int_range_min(value);
        if (low > limit) {
            return false;
        }
        *result = qMin(gst_value_get_int_range_max(value), limit);
        return true;
    }

    return false;
}

/** The highest framerate a structure allows, however it happens to spell it. */
bool fastestFramerate(const GstStructure *structure, int *numerator, int *denominator)
{
    const GValue *value = gst_structure_get_value(structure, "framerate");
    if (!value) {
        return false;
    }

    *numerator = 0;
    *denominator = 0;

    const auto keepIfFaster = [&](int num, int den) {
        if (den <= 0) {
            return;
        }
        if (*denominator <= 0 || static_cast<qint64>(num) * *denominator > static_cast<qint64>(*numerator) * den) {
            *numerator = num;
            *denominator = den;
        }
    };

    if (GST_VALUE_HOLDS_FRACTION(value)) {
        keepIfFaster(gst_value_get_fraction_numerator(value), gst_value_get_fraction_denominator(value));
    } else if (GST_VALUE_HOLDS_FRACTION_RANGE(value)) {
        const GValue *top = gst_value_get_fraction_range_max(value);
        keepIfFaster(gst_value_get_fraction_numerator(top), gst_value_get_fraction_denominator(top));
    } else if (GST_VALUE_HOLDS_LIST(value)) {
        for (guint i = 0; i < gst_value_list_get_size(value); ++i) {
            const GValue *entry = gst_value_list_get_value(value, i);
            if (GST_VALUE_HOLDS_FRACTION(entry)) {
                keepIfFaster(gst_value_get_fraction_numerator(entry), gst_value_get_fraction_denominator(entry));
            }
        }
    }

    if (*denominator <= 0 || *numerator <= 0) {
        return false;
    }

    // Nothing in a conference benefits from more than this, and asking for less
    // leaves the camera some headroom to actually keep up.
    if (static_cast<qint64>(*numerator) > static_cast<qint64>(30) * *denominator) {
        *numerator = 30;
        *denominator = 1;
    }
    return true;
}

/** Frees an element that was made but never added to a bin. */
void discard(GstElement *element)
{
    if (element) {
        gst_object_unref(element);
    }
}

}

namespace CameraSource {

GstCaps *bestFormat(GstCaps *offered, int maxHeight)
{
    if (!offered || gst_caps_is_any(offered)) {
        return nullptr;
    }

    Format best;

    for (guint i = 0; i < gst_caps_get_size(offered); ++i) {
        // Caps carrying a memory feature such as DMABuf need the matching downstream
        // elements, and the plain system memory variant is always offered alongside,
        // so only the plain one is considered.
        GstCapsFeatures *features = gst_caps_get_features(offered, i);
        if (features && !gst_caps_features_is_equal(features, GST_CAPS_FEATURES_MEMORY_SYSTEM_MEMORY)
            && !gst_caps_features_is_any(features)) {
            continue;
        }

        const GstStructure *structure = gst_caps_get_structure(offered, i);
        const gchar *name = gst_structure_get_name(structure);
        const bool jpeg = g_strcmp0(name, "image/jpeg") == 0;
        if (!jpeg && g_strcmp0(name, "video/x-raw") != 0) {
            continue;
        }

        Format candidate;
        candidate.jpeg = jpeg;
        if (!largestWithin(structure, "width", MaxWidth, &candidate.width)
            || !largestWithin(structure, "height", maxHeight, &candidate.height)) {
            continue;
        }
        if (!fastestFramerate(structure, &candidate.fpsNumerator, &candidate.fpsDenominator)) {
            continue;
        }

        if (candidate.beats(best)) {
            best = candidate;
        }
    }

    if (best.height == 0) {
        return nullptr;
    }

    return gst_caps_new_simple(best.jpeg ? "image/jpeg" : "video/x-raw", "width", G_TYPE_INT, best.width, "height",
        G_TYPE_INT, best.height, "framerate", GST_TYPE_FRACTION, best.fpsNumerator, best.fpsDenominator, nullptr);
}

GstCaps *anyFormatLike(GstCaps *offered)
{
    if (!offered || gst_caps_is_any(offered)) {
        return nullptr;
    }

    for (guint i = 0; i < gst_caps_get_size(offered); ++i) {
        GstCapsFeatures *features = gst_caps_get_features(offered, i);
        if (features && !gst_caps_features_is_equal(features, GST_CAPS_FEATURES_MEMORY_SYSTEM_MEMORY)
            && !gst_caps_features_is_any(features)) {
            continue;
        }

        const gchar *name = gst_structure_get_name(gst_caps_get_structure(offered, i));
        if (g_strcmp0(name, "image/jpeg") == 0 || g_strcmp0(name, "video/x-raw") == 0) {
            return gst_caps_new_empty_simple(name);
        }
    }

    return nullptr;
}

GstElement *wrap(GstElement *source, GstCaps *wanted)
{
    if (!source) {
        if (wanted) {
            gst_caps_unref(wanted);
        }
        return nullptr;
    }

    // Whether the frames need decoding is settled here rather than left to a
    // decodebin, because a decodebin has to interrogate the camera about every
    // format it can produce before it will commit to one, and asking a webcam that
    // question repeatedly is what makes the picture stutter and stall.
    const bool compressed = wanted && gst_caps_get_size(wanted) > 0
        && g_str_has_prefix(gst_structure_get_name(gst_caps_get_structure(wanted, 0)), "image/");

    GstElement *bin = gst_bin_new(nullptr);
    GstElement *filter = wanted ? gst_element_factory_make("capsfilter", nullptr) : nullptr;
    GstElement *decoder = compressed ? gst_element_factory_make("jpegdec", nullptr) : nullptr;

    if (!bin || (wanted && !filter) || (compressed && !decoder)) {
        qCWarning(KITSI_MEDIA) << "Could not build the camera source";
        discard(source);
        discard(filter);
        discard(decoder);
        discard(bin);
        if (wanted) {
            gst_caps_unref(wanted);
        }
        return nullptr;
    }

    // A camera keeps its own time, and it is not the time audio should be paced
    // against. Left to provide the pipeline clock it becomes the reference for the
    // whole call, and the audio side then runs flat out trying to follow a clock
    // that counts frames rather than samples. The microphone, or the speakers,
    // keep much better time for this purpose.
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(source), "provide-clock")) {
        g_object_set(source, "provide-clock", FALSE, nullptr);
    }

    // Frames are copied out of PipeWire because the call holds on to some, and a
    // frame still on screen when its stream is gone crashes when it is handed back.
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(source), "always-copy")) {
        g_object_set(source, "always-copy", TRUE, nullptr);
    }

    gst_bin_add(GST_BIN(bin), source);
    GstElement *tail = source;

    if (filter) {
        g_object_set(filter, "caps", wanted, nullptr);
        gst_bin_add(GST_BIN(bin), filter);
        if (!gst_element_link(tail, filter)) {
            qCWarning(KITSI_MEDIA) << "The camera would not accept the format it offered";
            gst_caps_unref(wanted);
            gst_object_unref(bin);
            return nullptr;
        }
        tail = filter;
    }

    if (wanted) {
        gst_caps_unref(wanted);
    }

    if (decoder) {
        gst_bin_add(GST_BIN(bin), decoder);
        if (!gst_element_link(tail, decoder)) {
            qCWarning(KITSI_MEDIA) << "Could not link the camera to its decoder";
            gst_object_unref(bin);
            return nullptr;
        }
        tail = decoder;
    }

    GstPad *tailPad = gst_element_get_static_pad(tail, "src");
    gst_element_add_pad(bin, gst_ghost_pad_new("src", tailPad));
    gst_object_unref(tailPad);

    return bin;
}

}
