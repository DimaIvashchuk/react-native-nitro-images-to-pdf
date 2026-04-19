import type { HybridObject } from "react-native-nitro-modules";
import type { CreatePdfOptions } from "../types";
export interface ImagesToPdf extends HybridObject<{
    ios: 'c++';
    android: 'c++';
}> {
    createPdf(options: CreatePdfOptions): Promise<void>;
}
