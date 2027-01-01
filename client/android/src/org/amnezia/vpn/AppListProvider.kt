import android.Manifest.permission.INTERNET
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageInfo
import android.content.pm.PackageManager
import android.content.pm.PackageManager.NameNotFoundException
import android.graphics.Bitmap
import android.graphics.Bitmap.Config.ARGB_8888
import androidx.core.graphics.drawable.toBitmapOrNull
import org.amnezia.vpn.util.Log
import org.json.JSONArray
import org.json.JSONObject

private const val TAG = "AppListProvider"

object AppListProvider {
    // Lists every app that either holds INTERNET or has a launcher activity: apps
    // like Shelter never ask for INTERNET yet users expect to pick them, and the
    // launcher-only set stays short enough to scroll.
    fun getAppList(pm: PackageManager, selfPackageName: String): String {
        val internetPackages = pm.getPackagesHoldingPermissions(arrayOf(INTERNET), 0)
            .map { it.packageName }
            .toHashSet()
        val launcherPackages = pm.queryIntentActivities(
            Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0
        ).map { it.activityInfo.packageName }

        val jsonArray = JSONArray()
        (internetPackages + launcherPackages)
            .filter { it != selfPackageName }
            .distinct()
            .mapNotNull { packageName ->
                try {
                    App(pm.getPackageInfo(packageName, 0), pm, packageName in internetPackages)
                } catch (e: NameNotFoundException) {
                    Log.w(TAG, "Package $packageName was not found: $e")
                    null
                }
            }
            .sortedWith(App::compareTo)
            .map(App::toJson)
            .forEach(jsonArray::put)
        return jsonArray.toString()
    }

    fun getAppIcon(pm: PackageManager, packageName: String, width: Int, height: Int): Bitmap {
        val icon = try {
            pm.getApplicationIcon(packageName)
        } catch (e: NameNotFoundException) {
            Log.e(TAG, "Package $packageName was not found: $e")
            pm.defaultActivityIcon
        }
        val w: Int = if (width > 0) width else icon.intrinsicWidth
        val h: Int = if (height > 0) height else icon.intrinsicHeight
        return icon.toBitmapOrNull(w, h, ARGB_8888)
            ?: Bitmap.createBitmap(w, h, ARGB_8888)
    }
}

private class App(
    pi: PackageInfo,
    pm: PackageManager,
    val hasInternet: Boolean,
    ai: ApplicationInfo? = pi.applicationInfo
) : Comparable<App> {
    val name: String?
    val packageName: String = pi.packageName
    val icon: Boolean = (ai?.icon ?: 0) != 0
    val isLaunchable: Boolean = pm.getLaunchIntentForPackage(packageName) != null

    init {
        val name = ai?.loadLabel(pm)?.toString()
        this.name = name?.takeIf { it != packageName }
    }

    override fun compareTo(other: App): Int {
        // Apps with INTERNET first, then the rest (Shelter and friends).
        val r = other.hasInternet.compareTo(hasInternet)
        if (r != 0) return r
        val l = other.isLaunchable.compareTo(isLaunchable)
        if (l != 0) return l
        if (name != other.name) {
            return when {
                name == null -> 1
                other.name == null -> -1
                else -> String.CASE_INSENSITIVE_ORDER.compare(name, other.name)
            }
        }
        return String.CASE_INSENSITIVE_ORDER.compare(packageName, other.packageName)
    }

    fun toJson(): JSONObject {
        val jsonObject = JSONObject()
        jsonObject.put("package", packageName)
        jsonObject.put("name", name)
        jsonObject.put("icon", icon)
        jsonObject.put("launchable", isLaunchable)
        jsonObject.put("internet", hasInternet)
        return jsonObject
    }
}
