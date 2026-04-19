export type ImageFit = 'none' | 'fill' | 'contain' | 'cover';

export type Page = {
    imagePath: string;
    imageFit?: ImageFit;
    width?: number;
    height?: number;
};

export type CreatePdfOptions = {
    outputPath: string;
    pages: Page[];
};