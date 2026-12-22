/*
 * CodecCaps: print what the framework's codec list (MediaCodecList, REGULAR_CODECS)
 * says about the video codecs at given sizes, the way players ask it: size support,
 * size and rate support, achievable frame rates, and whether a performance point
 * covers the size (Media3 checks that first on API 29 and later and treats "not
 * covered" as unsupported).
 *
 * Build (javac against the platform's android.jar, then d8):
 *   javac -source 17 -target 17 -cp ANDROID_JAR -d out CodecCaps.java
 *   d8 --min-api 30 --lib ANDROID_JAR --output out out/CodecCaps.class
 * Run on the device:
 *   CLASSPATH=/data/local/tmp/codeccaps.dex app_process /system/bin CodecCaps \
 *       [WxH@fps ...]          (default: 1536x2048@30 2048x1536@30 1536x2048@60)
 */
import android.media.MediaCodecInfo;
import android.media.MediaCodecInfo.CodecCapabilities;
import android.media.MediaCodecInfo.VideoCapabilities;
import android.media.MediaCodecInfo.VideoCapabilities.PerformancePoint;
import android.media.MediaCodecList;
import android.util.Range;

import java.util.List;

public class CodecCaps {
    public static void main(String[] args) {
        if (args.length == 0)
            args = new String[] { "1536x2048@30", "2048x1536@30", "1536x2048@60" };
        int n = args.length;
        int[] w = new int[n], h = new int[n];
        double[] fps = new double[n];
        for (int i = 0; i < n; i++) {
            String[] a = args[i].split("[x@]");
            w[i] = Integer.parseInt(a[0]);
            h[i] = Integer.parseInt(a[1]);
            fps[i] = a.length > 2 ? Double.parseDouble(a[2]) : 30;
        }
        for (MediaCodecInfo info : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
            for (String type : info.getSupportedTypes()) {
                if (!type.startsWith("video/"))
                    continue;
                CodecCapabilities cc = info.getCapabilitiesForType(type);
                VideoCapabilities vc = cc.getVideoCapabilities();
                if (vc == null)
                    continue;
                System.out.printf("%s %s %s hw=%b widths=%s heights=%s"
                        + " swap=%b%n",
                        info.isEncoder() ? "enc" : "dec", info.getName(), type,
                        info.isHardwareAccelerated(), vc.getSupportedWidths(),
                        vc.getSupportedHeights(),
                        cc.isFeatureSupported("can-swap-width-height"));
                List<PerformancePoint> pps = vc.getSupportedPerformancePoints();
                System.out.printf("    performance points: %s%n",
                        pps == null ? "none (not declared)" : pps.toString());
                for (int i = 0; i < n; i++) {
                    String cover = "-";
                    if (pps != null) {
                        PerformancePoint want = new PerformancePoint(w[i], h[i], (int) fps[i]);
                        cover = "no";
                        for (PerformancePoint pp : pps)
                            if (pp.covers(want)) { cover = "yes"; break; }
                    }
                    Range<Double> ach = null;
                    try {
                        ach = vc.getAchievableFrameRatesFor(w[i], h[i]);
                    } catch (IllegalArgumentException e) {
                        /* the size is not supported */
                    }
                    System.out.printf("    %dx%d@%s: size=%b size+rate=%b pp-covered=%s"
                            + " achievable=%s%n",
                            w[i], h[i], trim(fps[i]), vc.isSizeSupported(w[i], h[i]),
                            vc.areSizeAndRateSupported(w[i], h[i], fps[i]), cover,
                            ach == null ? "-" : ach.toString());
                }
            }
        }
    }

    private static String trim(double d) {
        return d == Math.rint(d) ? Long.toString((long) d) : Double.toString(d);
    }
}
