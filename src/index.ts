import { NitroModules } from "react-native-nitro-modules";
import type { ImagesToPdf } from "./specs/ImagesToPdf.nitro";

export const HybridNitroImagesToPdf = NitroModules.createHybridObject<ImagesToPdf>('ImagesToPdf');